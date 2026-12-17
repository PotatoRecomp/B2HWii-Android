// disc_verify_cli.cpp - desktop checks of runtime/disc/disc_verify.cpp (Verify Game File), Linux/WSL:
//   disc_verify_cli sha1                       SHA-1 against the FIPS 180 examples
//   disc_verify_cli verify IMAGE [damage...]   the launcher's check, its report as the launcher gets it
//   disc_verify_cli hashfiles IMAGE            every game file's size and SHA-1, read through GameDisc
// Damage is made in the reads, the image is never written:
//   --flip OFFSET        that byte of the image reads inverted
//   --flips OFFSET COUNT STEP   COUNT bytes from OFFSET, STEP apart, read inverted
//   --zero OFFSET SIZE   those bytes read as zeros
//   --cut SIZE           the image ends there (reads past it fail, its size is SIZE)
// Build: g++ -std=gnu++20 -O2 -pthread -I runtime/disc runtime/tests/disc_verify_cli.cpp -lzstd
#include "../disc/disc_verify.cpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cinttypes>

namespace {

struct Damage {
    std::vector<uint64_t> flips;
    std::vector<std::pair<uint64_t, uint64_t>> zeros;
    uint64_t cut = 0;
};

disc::ReadAt Reader(int fd, const Damage& damage) {
    return [fd, damage](uint64_t offset, void* out, size_t size) {
        if (damage.cut != 0 && offset + size > damage.cut) return false;
        auto* bytes = static_cast<uint8_t*>(out);
        size_t done = 0;
        while (done < size) {
            const ssize_t got = pread(fd, bytes + done, size - done, static_cast<off_t>(offset + done));
            if (got <= 0) return false;
            done += static_cast<size_t>(got);
        }
        for (const uint64_t flip : damage.flips) {
            if (flip >= offset && flip < offset + size) bytes[flip - offset] ^= 0xFF;
        }
        for (const auto& [start, length] : damage.zeros) {
            const uint64_t from = std::max(start, offset), to = std::min(start + length, offset + size);
            if (from < to) std::memset(bytes + (from - offset), 0, static_cast<size_t>(to - from));
        }
        return true;
    };
}

int Sha1Test() {
    struct Case {
        std::string input;
        const char* digest;
    };
    const Case cases[] = {
        {"abc", "a9993e364706816aba3e25717850c26c9cd0d89d"},
        {"", "da39a3ee5e6b4b0d3255bfef95601890afd80709"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "84983e441c3bd26ebaae4aa1f95129e5e54670f1"},
        {std::string(1000000, 'a'), "34aa973cd4c4daa4f61eeb2bdbad27316534016f"},
    };
    int failed = 0;
    for (const Case& c : cases) {
        uint8_t sha[20];
        disc::Sha1::Of(reinterpret_cast<const uint8_t*>(c.input.data()), c.input.size(), sha);
        const std::string got = disc::Hex(sha, sizeof(sha));
        std::printf("%s %s\n", got == c.digest ? "ok  " : "FAIL", got.c_str());
        failed += got != c.digest;
    }
    // Fed in odd pieces, as Update allows.
    disc::Sha1 pieces;
    const std::string text(1000000, 'a');
    for (size_t at = 0, step = 1; at < text.size(); at += step, step = step * 3 % 97 + 1) {
        pieces.Update(reinterpret_cast<const uint8_t*>(text.data()) + at, std::min(step, text.size() - at));
    }
    uint8_t sha[20];
    pieces.Final(sha);
    const bool ok = disc::Hex(sha, sizeof(sha)) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f";
    std::printf("%s pieces\n", ok ? "ok  " : "FAIL");
    return failed + !ok;
}

int Verify(const char* path, const Damage& damage) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return 2;
    struct stat st {};
    fstat(fd, &st);
    const uint64_t size = damage.cut != 0 ? damage.cut : static_cast<uint64_t>(st.st_size);
    int ticks = 0;
    const disc::VerifyReport report = disc::Verify(Reader(fd, damage), size,
        [&ticks](uint64_t done, uint64_t total, const std::string& file) {
            if (++ticks % 20 == 0) {
                std::fprintf(stderr, "  %5.1f%% %s\n", total != 0 ? 100.0 * static_cast<double>(done) / static_cast<double>(total) : 0.0,
                             file.c_str());
            }
            return true;
        });
    std::fputs(disc::ReportText(report).c_str(), stdout);
    close(fd);
    return 0;
}

int HashFiles(const char* path) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return 2;
    std::string message;
    auto game = disc::GameDisc::Open(Reader(fd, {}), message);
    if (!game) {
        std::printf("failed: %s\n", message.c_str());
        return 4;
    }
    std::vector<uint8_t> buffer(4 << 20);
    for (const disc::DiscFile& file : game->Files()) {
        disc::Sha1 sha;
        for (uint64_t at = 0; at < file.size;) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(buffer.size(), file.size - at));
            if (!game->Read(file.offset + at, buffer.data(), take, &message)) {
                std::printf("failed: %s: %s\n", file.path.c_str(), message.c_str());
                return 4;
            }
            sha.Update(buffer.data(), take);
            at += take;
        }
        uint8_t digest[20];
        sha.Final(digest);
        std::printf("%s %" PRIu64 " %s\n", disc::Hex(digest, sizeof(digest)).c_str(), file.size, file.path.c_str());
    }
    close(fd);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "sha1") == 0) return Sha1Test();
    if (argc == 3 && std::strcmp(argv[1], "hashfiles") == 0) return HashFiles(argv[2]);
    if (argc >= 3 && std::strcmp(argv[1], "verify") == 0) {
        Damage damage;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--flip") == 0 && i + 1 < argc) {
                damage.flips.push_back(std::strtoull(argv[++i], nullptr, 0));
            } else if (std::strcmp(argv[i], "--flips") == 0 && i + 3 < argc) {
                const uint64_t start = std::strtoull(argv[i + 1], nullptr, 0);
                const uint64_t count = std::strtoull(argv[i + 2], nullptr, 0), step = std::strtoull(argv[i + 3], nullptr, 0);
                for (uint64_t n = 0; n < count; ++n) damage.flips.push_back(start + n * step);
                i += 3;
            } else if (std::strcmp(argv[i], "--zero") == 0 && i + 2 < argc) {
                const uint64_t start = std::strtoull(argv[i + 1], nullptr, 0);
                damage.zeros.emplace_back(start, std::strtoull(argv[i + 2], nullptr, 0));
                i += 2;
            } else if (std::strcmp(argv[i], "--cut") == 0 && i + 1 < argc) {
                damage.cut = std::strtoull(argv[++i], nullptr, 0);
            } else {
                return 2;
            }
        }
        return Verify(argv[2], damage);
    }
    std::fputs("usage: disc_verify_cli sha1 | verify IMAGE [--flip OFFSET] [--zero OFFSET SIZE] [--cut SIZE] | "
               "hashfiles IMAGE\n", stderr);
    return 2;
}
