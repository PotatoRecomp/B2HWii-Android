// disc_import_jni.cpp - the launcher's way into disc_extract and disc_verify (com.shiinobu.basara.DiscImport).
#include "disc_extract.h"
#include "disc_verify.h"

#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

disc::ReadAt FileReader(int fd) {
    return [fd](uint64_t offset, void* out, size_t size) {
        auto* bytes = static_cast<char*>(out);
        while (size != 0) {
            const ssize_t got = pread64(fd, bytes, size, static_cast<off64_t>(offset));
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            bytes += got;
            offset += static_cast<uint64_t>(got);
            size -= static_cast<size_t>(got);
        }
        return true;
    };
}

// An open game for the patch installer (GamePatch.java): the disc and its files by path, read a piece at a
// time, since the archives a translation rebuilds (linkDt01.afs, 1.4 GB) don't fit one Java array.
struct OpenGame {
    std::unique_ptr<disc::GameDisc> disc;
    std::unordered_map<std::string, const disc::DiscFile*> files;
};

const disc::DiscFile* FindFile(JNIEnv* env, OpenGame* game, jstring path) {
    const char* chars = env->GetStringUTFChars(path, nullptr);
    const auto found = game->files.find(chars);
    env->ReleaseStringUTFChars(path, chars);
    return found != game->files.end() ? found->second : nullptr;
}

}  // namespace

extern "C" {

JNIEXPORT jbyteArray JNICALL Java_com_shiinobu_basara_DiscImport_readHeader(JNIEnv* env, jclass, jint fd) {
    uint8_t header[8];
    std::string message;
    if (!disc::ReadHeader(FileReader(fd), header, message)) {
        env->ThrowNew(env->FindClass("java/io/IOException"), message.c_str());
        return nullptr;
    }
    jbyteArray result = env->NewByteArray(sizeof(header));
    if (result != nullptr) {
        env->SetByteArrayRegion(result, 0, sizeof(header), reinterpret_cast<const jbyte*>(header));
    }
    return result;
}

JNIEXPORT jstring JNICALL Java_com_shiinobu_basara_DiscImport_extract(JNIEnv* env, jclass, jint fd, jstring outDir,
                                                                       jlong freeBytes, jobject listener) {
    const char* chars = env->GetStringUTFChars(outDir, nullptr);
    const std::string path(chars);
    env->ReleaseStringUTFChars(outDir, chars);
    const jmethodID onProgress = env->GetMethodID(env->GetObjectClass(listener), "onProgress", "(JJ)Z");
    const disc::Result result = disc::Extract(FileReader(fd), path, static_cast<uint64_t>(freeBytes),
        [&](uint64_t done, uint64_t total) {
            return env->CallBooleanMethod(listener, onProgress, static_cast<jlong>(done), static_cast<jlong>(total)) == JNI_TRUE;
        });
    switch (result.status) {
        case disc::Result::Status::Ok: return nullptr;
        case disc::Result::Status::Cancelled: return env->NewStringUTF("");
        default: return env->NewStringUTF(result.message.c_str());
    }
}

JNIEXPORT jlongArray JNICALL Java_com_shiinobu_basara_DiscImport_fileSizes(JNIEnv* env, jclass, jint fd,
                                                                          jobjectArray paths) {
    std::string message;
    const std::unique_ptr<disc::GameDisc> disc = disc::GameDisc::Open(FileReader(fd), message);
    if (!disc) {
        env->ThrowNew(env->FindClass("java/io/IOException"), message.c_str());
        return nullptr;
    }
    const jsize count = env->GetArrayLength(paths);
    std::vector<jlong> sizes(static_cast<size_t>(count), -1);
    for (jsize i = 0; i < count; ++i) {
        auto* path = static_cast<jstring>(env->GetObjectArrayElement(paths, i));
        const char* chars = env->GetStringUTFChars(path, nullptr);
        for (const disc::DiscFile& file : disc->Files()) {
            if (file.path == chars) sizes[static_cast<size_t>(i)] = static_cast<jlong>(file.size);
        }
        env->ReleaseStringUTFChars(path, chars);
        env->DeleteLocalRef(path);
    }
    jlongArray result = env->NewLongArray(count);
    if (result != nullptr) env->SetLongArrayRegion(result, 0, count, sizes.data());
    return result;
}

JNIEXPORT jlong JNICALL Java_com_shiinobu_basara_DiscImport_openGame(JNIEnv* env, jclass, jint fd) {
    std::string message;
    auto game = std::make_unique<OpenGame>();
    game->disc = disc::GameDisc::Open(FileReader(fd), message);
    if (!game->disc) {
        env->ThrowNew(env->FindClass("java/io/IOException"), message.c_str());
        return 0;
    }
    for (const disc::DiscFile& file : game->disc->Files()) game->files.emplace(file.path, &file);
    return reinterpret_cast<jlong>(game.release());
}

JNIEXPORT jlong JNICALL Java_com_shiinobu_basara_DiscImport_gameFileSize(JNIEnv* env, jclass, jlong handle,
                                                                         jstring path) {
    const disc::DiscFile* file = FindFile(env, reinterpret_cast<OpenGame*>(handle), path);
    return file != nullptr ? static_cast<jlong>(file->size) : -1;
}

JNIEXPORT void JNICALL Java_com_shiinobu_basara_DiscImport_readGameFile(JNIEnv* env, jclass, jlong handle,
                                                                        jstring path, jlong offset,
                                                                        jbyteArray buffer, jint length) {
    auto* game = reinterpret_cast<OpenGame*>(handle);
    const disc::DiscFile* file = FindFile(env, game, path);
    if (file == nullptr || offset < 0 || length < 0 || length > env->GetArrayLength(buffer)
        || static_cast<uint64_t>(offset) + static_cast<uint64_t>(length) > file->size) {
        env->ThrowNew(env->FindClass("java/io/IOException"), "read outside the game file");
        return;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    std::string error;
    if (!bytes.empty() && !game->disc->Read(file->offset + static_cast<uint64_t>(offset), bytes.data(), bytes.size(),
                                            &error)) {
        env->ThrowNew(env->FindClass("java/io/IOException"), (file->path + ": " + error).c_str());
        return;
    }
    env->SetByteArrayRegion(buffer, 0, length, reinterpret_cast<const jbyte*>(bytes.data()));
}

JNIEXPORT void JNICALL Java_com_shiinobu_basara_DiscImport_closeGame(JNIEnv*, jclass, jlong handle) {
    delete reinterpret_cast<OpenGame*>(handle);
}

JNIEXPORT jstring JNICALL Java_com_shiinobu_basara_DiscImport_verify(JNIEnv* env, jclass, jint fd, jobject listener) {
    struct stat st {};
    const uint64_t size = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
    const jmethodID onProgress =
        env->GetMethodID(env->GetObjectClass(listener), "onProgress", "(JJLjava/lang/String;)Z");
    const disc::VerifyReport report = disc::Verify(FileReader(fd), size,
        [&](uint64_t done, uint64_t total, const std::string& file) {
            jstring name = env->NewStringUTF(file.c_str());
            const bool go = env->CallBooleanMethod(listener, onProgress, static_cast<jlong>(done),
                                                   static_cast<jlong>(total), name) == JNI_TRUE;
            env->DeleteLocalRef(name);
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                return false;
            }
            return go;
        });
    return env->NewStringUTF(disc::ReportText(report).c_str());
}

}  // extern "C"
