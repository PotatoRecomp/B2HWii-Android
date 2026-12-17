// Host check of the top-down battle camera (runtime/src/hle/basara_topcam.cpp) and the camera distance cheat's
// hand-over to it (runtime/src/cheats.cpp), on the game's own lookAt: a battle camera is laid out in guest RAM as
// 8004FE9C has it when it calls the lookAt wrapper 802BF3AC (cam in r31, r3 the view +0xA7C, r4 the eye +0xAEC,
// r5 the up +0xBF0 = (0,-1,0), r6 the target +0xACC, lr 8004FF1C), the hook runs on that context, and ppc_interp.h
// then runs 802BF3AC and C_MTXLookAt (80365D70) from main.dol on the registers the hook left (VECNormalize and
// VECCrossProduct, paired-single helpers the interpreter does not carry, are done in C++). Checked:
// - the game's own view: its target in the middle of the picture, world +Y up on screen (the wrapper negates the
//   game's up), so "above" is +Y for the game's camera;
// - the hook changes neither the camera's fields nor any guest byte but its 32 at sp+0x40 in 8004FE9C's frame;
// - eased in (0.3 s), the character's middle (its position +4 of +0x960, 10 up) in the middle of the picture at the
//   chosen distance, the view pitched down by the chosen angle, the same right vector as the game's view (the
//   heading kept: the stick moves the character the way the screen shows), the eye above the character;
// - the cutaway: 802BF3F4's near plane (f8) moved to the plane kCutHeight above that point along the line of sight,
//   which a C_MTXPerspective of those numbers clips nearer than; the game's own near when it is off;
// - a script event (+0x24), a shot (+0x9B4), another mode (+0xC3C), another caller, another camera: the game's
//   camera at once; split screen: player 2's camera too; turned off: eased out;
// - a hero's skill shot (an event playing a camera of the followed character's own table, cPl +0x7E8) and mode 3:
//   the top-down view stays with the heading it had, turning to the game's after the shot; the battle end's camera
//   10 and keep skills off: the game's camera at once;
// - the camera distance cheat pulls the top-down eye back instead of widening the view while top-down is on; with
//   top-down off it widens through a skill shot, not in a scripted event, and eases back in after one.
// Build and run from this folder (Linux or WSL; the stub headers stand in for the runtime):
//   clang++ -std=c++20 -O1 -Istub -I../../runtime/include topcamtest.cpp -o topcamtest
//   ./topcamtest ../../assets/basara-heroes/sys/main.dol
// and with the PC switches: BASARA_TOPCAM=0 (never), BASARA_TOPCAM=60,180 (the env's view over the setting's),
// BASARA_TOPCAM_CUT=0 (no cutaway), BASARA_CAMERA_KEEP_SKILLS=0 (skill shots the game's), BASARA_LOG_CAMERA=1.
#include "ppc_interp.h"

#include "../../runtime/src/cheats.cpp"
#include "../../runtime/src/hle/basara_topcam.cpp"

#include <array>
#include <string>
#include <thread>

namespace {

constexpr uint32_t kCam = 0x81000000u, kCam2 = 0x81002000u, kOther = 0x81004000u, kChar = 0x81010000u;
constexpr uint32_t kTable = 0x81020000u;  // the character's camera table (cPl +0x7E8)
constexpr uint32_t kSp = 0x81100000u;
constexpr uint32_t kSdaCameras = 0x806626A0u, kFlags = 0x80560130u;
constexpr uint32_t kWrapper = 0x802BF3ACu, kNormalize = 0x8036626Cu, kCross = 0x80366314u;
constexpr double kDeg = 3.14159265358979323846 / 180.0;

int g_failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    }
}
bool Near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

struct V {
    double x, y, z;
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double Dotv(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double Len(V a) { return std::sqrt(Dotv(a, a)); }
V Unit(V a) { return a * (1.0 / Len(a)); }

float RF(uint32_t a) { return std::bit_cast<float>(ppc::R32(a)); }
void WF(uint32_t a, double v) { ppc::W32(a, std::bit_cast<uint32_t>(float(v))); }
V RV(uint32_t a) { return {RF(a), RF(a + 4), RF(a + 8)}; }
void WV(uint32_t a, V v) { WF(a, v.x); WF(a + 4, v.y); WF(a + 8, v.z); WF(a + 12, 1.0); }

// The paired-single helpers C_MTXLookAt calls, as the SDK defines them.
bool NativeCall(uint32_t target, ppc::State& s) {
    if (target == kNormalize) {  // VECNormalize(src r3, dst r4)
        const V v = RV(s.r[3]);
        const V u = Unit(v);
        WF(s.r[4], u.x), WF(s.r[4] + 4, u.y), WF(s.r[4] + 8, u.z);
        return true;
    }
    if (target == kCross) {  // VECCrossProduct(a r3, b r4, a x b r5)
        const V a = RV(s.r[3]), b = RV(s.r[4]);
        WF(s.r[5], a.y * b.z - a.z * b.y), WF(s.r[5] + 4, a.z * b.x - a.x * b.z), WF(s.r[5] + 8, a.x * b.y - a.y * b.x);
        return true;
    }
    return false;
}

void LayOut(uint32_t cam, V eye, V target, V character) {
    for (uint32_t i = 0; i < 0x1000u; i += 4) ppc::W32(cam + i, 0);
    WV(cam + 0xAECu, eye);
    WV(cam + 0xACCu, target);
    WV(cam + 0xBF0u, {0, -1, 0});
    WF(cam + 0xC30u, 40.0);
    ppc::W32(cam + 0x960u, kChar);
    ppc::W32(cam + 0x95Cu, kChar);
    WV(kChar + 4u, character);
}

CpuContext LookAtContext(uint32_t cam) {
    CpuContext c{};
    c.gpr[1] = kSp;
    c.gpr[31] = cam;
    c.gpr[3] = cam + 0xA7Cu;
    c.gpr[4] = cam + 0xAECu;
    c.gpr[5] = cam + 0xBF0u;
    c.gpr[6] = cam + 0xACCu;
    c.lr = 0x8004FF1Cu;
    return c;
}

// 802BF3AC on the hook's registers; the 3x4 view matrix it leaves at r3.
std::array<double, 12> RunLookAt(const CpuContext& c) {
    ppc::State s;
    for (int i = 0; i < 32; ++i) s.r[i] = c.gpr[i];
    ppc::Run(kWrapper, s, [](uint32_t) { return 2; });
    std::array<double, 12> m{};
    for (int i = 0; i < 12; ++i) m[i] = RF(c.gpr[3] + 4u * i);
    return m;
}

V Transform(const std::array<double, 12>& m, V p) {
    return {m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
            m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
}
V Row(const std::array<double, 12>& m, int r) { return {m[4 * r], m[4 * r + 1], m[4 * r + 2]}; }

void Sleep() { std::this_thread::sleep_for(std::chrono::milliseconds(25)); }

// Runs the hook until it stops easing (or `limit` calls); the calls that redirected the eye.
int Settle(uint32_t cam, int limit) {
    int redirected = 0;
    for (int i = 0; i < limit; ++i) {
        CpuContext c = LookAtContext(cam);
        BasaraTopCam_BeforeLookAt(&c);
        redirected += c.gpr[4] != cam + 0xAECu;
        Sleep();
    }
    return redirected;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<uint8_t> ram;
    ppc::LoadDol(argc > 1 ? argv[1] : "main.dol", ram);
    ppc::g_ram = ram.data();
    ppc::g_nativeCall = NativeCall;
    const char* envTop = std::getenv("BASARA_TOPCAM");
    const char* envCut = std::getenv("BASARA_TOPCAM_CUT");
    const bool envOff = envTop != nullptr && std::string(envTop) == "0";
    const bool envView = envTop != nullptr && std::strchr(envTop, ',') != nullptr;
    const bool cutOff = envCut != nullptr && std::strtof(envCut, nullptr) <= 0.0f;
    const double pitch = envView ? 60.0 : 75.0, distance = envView ? 180.0 : 230.0;
    const char* envKeep = std::getenv("BASARA_CAMERA_KEEP_SKILLS");
    const bool keepEnv = envKeep != nullptr && *envKeep != '\0';
    const bool keepSkills = !keepEnv || std::atoi(envKeep) != 0;
    for (uint32_t a = kTable; a < kTable + 0x400u; a += 4) ppc::W32(a, 0);

    // A battle camera 61 units behind and a little above its target, 16 above the character; heading not along
    // an axis, so a mixed-up component shows.
    const V character{1200.0, 35.0, -800.0};
    const V forward = Unit({0.6, 0.0, -0.8});
    const V target = character + V{0, 16, 0} + forward * 4.0;
    const V eye = target - forward * 58.0 + V{0, 18, 0};
    LayOut(kCam, eye, target, character);
    ppc::W32(kSdaCameras, kCam);
    ppc::W32(kSdaCameras + 4u, 0);
    ppc::W32(kFlags, 0);

    // The game's own view.
    const std::array<double, 12> game = RunLookAt(LookAtContext(kCam));
    {
        const V t = Transform(game, target);
        Check(Near(t.x, 0, 1e-3) && Near(t.y, 0, 1e-3) && Near(t.z, -Len(target - eye), 1e-2),
              "game view: target in the middle, in front");
        Check(Row(game, 1).y > 0.9, "game view: world +Y is up on screen");
    }

    // Off: no redirect.
    TopCam::SetView(0, 0);
    Check(Settle(kCam, 3) == (envView ? 2 : 0), "off: the game's camera (or the env's view)");
    TopCam::SetView(0, 0);

    // On, High; the first call only takes the camera (no time has passed for it).
    TopCam::SetView(75, 230);
    for (uint32_t a = kSp - 0x100u; a < kSp + 0x100u; a += 4) ppc::W32(a, 0xA5A5A5A5u);
    std::vector<uint8_t> camBefore(ram.begin() + (kCam - ppc::kBase), ram.begin() + (kCam - ppc::kBase) + 0x1000);
    double lastEyeDistance = -1.0;
    bool monotonic = true;
    int calls = 0;
    for (; calls < 40; ++calls) {
        CpuContext c = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&c);
        if (calls == 1 && !envOff) {
            bool confined = true;
            for (uint32_t a = kSp - 0x100u; a < kSp + 0x100u; a += 4) {
                const bool scratch = a >= kSp + 0x40u && a < kSp + 0x60u;
                if (!scratch && ppc::R32(a) != 0xA5A5A5A5u) confined = false;
            }
            Check(confined, "the hook writes only sp+0x40..0x5F");
            Check(c.gpr[4] == kSp + 0x40u && c.gpr[6] == kSp + 0x50u && c.gpr[5] == kCam + 0xBF0u,
                  "eye and target from the frame, the game's up");
        }
        if (c.gpr[4] != kCam + 0xAECu) {
            const double d = Len(RV(c.gpr[4]) - eye);
            if (d < lastEyeDistance - 1e-3) monotonic = false;
            lastEyeDistance = d;
        }
        if (TopCam::Blend(kCam) >= 1.0f) break;
        Sleep();
    }
    std::vector<uint8_t> camAfter(ram.begin() + (kCam - ppc::kBase), ram.begin() + (kCam - ppc::kBase) + 0x1000);
    Check(camBefore == camAfter, "the camera's fields are the game's");
    if (envOff) {
        Check(TopCam::Blend(kCam) == 0.0f, "BASARA_TOPCAM=0: never");
    } else {
        Check(calls >= 5 && calls <= 16, "eases in over about 0.3 s");
        Check(monotonic, "the eye moves steadily away from the game's");
        CpuContext c = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&c);
        const std::array<double, 12> top = RunLookAt(c);
        const V centre = character + V{0, 10, 0};
        const V v = Transform(top, centre);
        std::printf("top-down: centre in view (%.4f, %.4f, %.3f), pitch %.3f, right (%.4f %.4f %.4f) vs game (%.4f %.4f "
                    "%.4f)\n", v.x, v.y, v.z, std::asin(Row(top, 2).y) / kDeg, Row(top, 0).x, Row(top, 0).y,
                    Row(top, 0).z, Row(game, 0).x, Row(game, 0).y, Row(game, 0).z);
        Check(Near(v.x, 0, 1e-2) && Near(v.y, 0, 1e-2) && Near(v.z, -distance, 2e-2), "the character in the middle");
        Check(Near(std::asin(Row(top, 2).y) / kDeg, pitch, 1e-2), "pitched down by the chosen angle");
        Check(Len(Row(top, 0) - Row(game, 0)) < 1e-4, "the game's heading (same right vector)");
        const V topEye = RV(c.gpr[4]);
        Check(topEye.y > centre.y + distance * std::sin(pitch * kDeg) - 0.1, "the eye above the character");
        Check(Dotv(Row(top, 1), forward) > 0.0 && Row(top, 1).y > 0.0, "screen up is ahead of the character");

        // The cutaway.
        CpuContext p{};
        p.gpr[1] = kSp;
        p.gpr[31] = kCam;
        p.gpr[3] = kCam + 0xA2Cu;
        p.lr = 0x8004FF4Cu;
        p.fpr[1].d = 40.0;
        p.fpr[8].d = 2.0;
        WF(kSp + 8u, 16777215.0);
        BasaraTopCam_BeforePerspective(&p);
        const double cut = distance - 40.0 / std::sin(pitch * kDeg);
        std::printf("cutaway: near %.3f (expected %.3f)\n", p.fpr[8].d, cutOff ? 2.0 : cut);
        Check(Near(p.fpr[8].d, cutOff ? 2.0 : cut, 1e-3), "near plane at the cutaway");
        if (!cutOff) {
            // C_MTXPerspective's depth row: z_clip = -n/(f-n) z - f n/(f-n), w = -z; clipped where z_clip > 0
            // (GX's [-w, 0]), that is where -z < n.
            // Straight above the point looked at, the plane is 40 / sin^2(pitch) up (40 along the line of sight).
            auto visible = [&](V point) { return -Transform(top, point).z > p.fpr[8].d; };
            const double roof = 40.0 / (std::sin(pitch * kDeg) * std::sin(pitch * kDeg));
            Check(visible(centre) && visible(character) && visible(centre + V{0, 30, 0}),
                  "the character and what is close above it stay");
            Check(!visible(centre + V{0, roof * 1.2, 0}) && !visible(topEye + (centre - topEye) * 0.5),
                  "a roof between the eye and the character is cut away");
        }
        // Another caller of the perspective wrapper: untouched.
        CpuContext q = p;
        q.fpr[8].d = 2.0;
        q.lr = 0x8004F748u;
        BasaraTopCam_BeforePerspective(&q);
        Check(q.fpr[8].d == 2.0, "only 8004FF48's perspective");

        // The camera distance cheat: the top-down eye goes back, the view does not widen.
        Cheats::SetCameraDistance(2.0f);
        CpuContext c2 = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&c2);
        const V v2 = Transform(RunLookAt(c2), centre);
        Check(Near(v2.z, -2.0 * distance, 5e-2), "camera distance pulls the top-down eye back");
        CpuContext w = p;
        w.fpr[1].d = 40.0;
        BasaraCheats_BeforePerspective(&w);
        Check(w.fpr[1].d == 40.0, "no wider view while top-down is on");

        // A script event, a special-move shot, another mode: the game's camera at once.
        const uint32_t fields[3][2] = {{0x24u, 1u}, {0x9B4u, 0x01000000u}, {0xC3Cu, 5u}};
        for (const auto& f : fields) {
            ppc::W32(kCam + f[0], f[1]);
            CpuContext e = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&e);
            Check(e.gpr[4] == kCam + 0xAECu && TopCam::Blend(kCam) == 0.0f, "scripted camera: the game's at once");
            ppc::W32(kCam + f[0], 0);
            Settle(kCam, 16);
        }

        // A hero's skill shot: an event playing a camera of the character's own table (cPl +0x7E8, an offset from
        // the table at +8 + 4 id, the keyframes 4 past it) keeps the top-down view, with the heading it had, while
        // the shot swings the game's camera around; the camera distance's weight stays.
        ppc::W32(kChar + 0x7E8u, kTable);
        ppc::W32(kTable + 8u + 4u * 15u, 0x200u);  // camera 15
        ppc::W32(kTable + 8u + 4u * 10u, 0x300u);  // camera 10, the battle end's winner shot
        CpuContext before = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&before);
        const V rightBefore = Row(RunLookAt(before), 0);
        const V swung = Unit({0.8, 0.0, 0.6});
        const V swungTarget = character + V{0, 16, 0} + swung * 4.0;
        WV(kCam + 0xAECu, swungTarget - swung * 30.0 + V{0, 5, 0});
        WV(kCam + 0xACCu, swungTarget);
        const V swungRight = Row(RunLookAt(LookAtContext(kCam)), 0);
        ppc::W32(kCam + 0x24u, 1);
        ppc::W32(kCam + 0x28u, kTable + 0x204u);
        CpuContext k1 = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&k1);
        if (keepSkills) {
            const std::array<double, 12> held = RunLookAt(k1);
            const V kc = Transform(held, centre);
            Check(k1.gpr[4] == kSp + 0x40u && TopCam::Blend(kCam) == 1.0f, "skill shot: the top-down view stays");
            Check(Len(Row(held, 0) - rightBefore) < 1e-4, "skill shot: the heading held");
            Check(Near(kc.x, 0, 1e-2) && Near(kc.y, 0, 1e-2), "skill shot: the character in the middle");
            Check(TopCam::DistanceWeight(kCam) == 1.0f, "skill shot: the camera distance stays");
            // Its end: the heading turns to the game's new one over about 0.3 s, no jump.
            ppc::W32(kCam + 0x24u, 0);
            CpuContext e1 = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&e1);
            Check(Len(Row(RunLookAt(e1), 0) - rightBefore) < 0.2, "after the shot: no jump in heading");
            Settle(kCam, 16);
            CpuContext e2 = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&e2);
            Check(Len(Row(RunLookAt(e2), 0) - swungRight) < 1e-3, "after the shot: the game's heading again");
            // Mode 3, one hero's skill camera: kept too.
            ppc::W32(kCam + 0xC3Cu, 3);
            CpuContext m3 = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&m3);
            Check(m3.gpr[4] == kSp + 0x40u && TopCam::Blend(kCam) == 1.0f, "mode 3: kept");
            ppc::W32(kCam + 0xC3Cu, 0);
            Settle(kCam, 16);
        } else {
            Check(k1.gpr[4] == kCam + 0xAECu && TopCam::Blend(kCam) == 0.0f,
                  "BASARA_CAMERA_KEEP_SKILLS=0: a skill shot shows the game's camera");
        }
        // The battle end's camera 10: the game's at once.
        ppc::W32(kCam + 0x24u, 1);
        ppc::W32(kCam + 0x28u, kTable + 0x304u);
        CpuContext g1 = LookAtContext(kCam);
        BasaraTopCam_BeforeLookAt(&g1);
        Check(g1.gpr[4] == kCam + 0xAECu && TopCam::Blend(kCam) == 0.0f && TopCam::DistanceWeight(kCam) == 0.0f,
              "camera 10: the game's at once");
        ppc::W32(kCam + 0x24u, 0);
        Settle(kCam, 16);
        // Keep skills turned off in the settings: the skill shot shows the game's camera, as before.
        if (keepSkills && !keepEnv) {
            TopCam::SetKeepSkills(false);
            ppc::W32(kCam + 0x24u, 1);
            ppc::W32(kCam + 0x28u, kTable + 0x204u);
            CpuContext o1 = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&o1);
            Check(o1.gpr[4] == kCam + 0xAECu && TopCam::Blend(kCam) == 0.0f,
                  "keep skills off: a skill shot shows the game's camera");
            ppc::W32(kCam + 0x24u, 0);
            Settle(kCam, 16);
            TopCam::SetKeepSkills(true);
        }
        WV(kCam + 0xAECu, eye);
        WV(kCam + 0xACCu, target);
        Settle(kCam, 16);

        // Another caller or another camera: untouched.
        CpuContext o = LookAtContext(kCam);
        o.lr = 0x8004F718u;
        BasaraTopCam_BeforeLookAt(&o);
        Check(o.gpr[4] == kCam + 0xAECu, "only 8004FF18's lookAt");
        LayOut(kOther, eye, target, character);
        Check(Settle(kOther, 3) == 0, "not a camera of the SDA's");
        // Split screen: player 2's camera too.
        LayOut(kCam2, eye, target, character);
        ppc::W32(kSdaCameras + 4u, kCam2);
        Check(Settle(kCam2, 3) == 0, "player 2's camera only in split screen");
        ppc::W32(kFlags, 0x20u);
        Check(Settle(kCam2, 16) > 10, "split screen: player 2's camera");

        // With the camera distance back to 1 and the widened view on when top-down is off.
        Cheats::SetCameraDistance(1.0f);
        // A low, far Custom view: the cutaway stops short of the ground at the bottom of the picture.
        if (!envView && !cutOff) {
            TopCam::SetView(30, 300);
            CpuContext l = LookAtContext(kCam);
            BasaraTopCam_BeforeLookAt(&l);
            const std::array<double, 12> low = RunLookAt(l);
            CpuContext lp = p;
            lp.fpr[8].d = 2.0;
            BasaraTopCam_BeforePerspective(&lp);
            // The bottom edge of the view (802BF3F4's vertical half angle: tan 20 / 0.9333), down to the
            // character's level.
            const double half = std::atan(std::tan(20.0 * kDeg) / 0.93333334);
            const V dirView = Unit({0.0, -std::tan(half), -1.0});
            const V dir = Row(low, 0) * dirView.x + Row(low, 1) * dirView.y + Row(low, 2) * dirView.z;
            const V lowEye = RV(l.gpr[4]);
            const V ground = lowEye + dir * ((character.y - lowEye.y) / dir.y);
            const double groundDepth = -Transform(low, ground).z;
            std::printf("low view: near %.1f, the ground at the bottom edge %.1f deep (the plain cutaway %.1f)\n",
                        lp.fpr[8].d, groundDepth, 300.0 - 40.0 / std::sin(30.0 * kDeg));
            Check(lp.fpr[8].d > 100.0 && lp.fpr[8].d < groundDepth * 0.95,
                  "low view: the cutaway stops short of the ground");
            TopCam::SetView(75, 230);
        }
        if (!envView) {
            TopCam::SetView(0, 0);
            const int easing = Settle(kCam, 20);
            std::printf("eased out over %d calls\n", easing);
            Check(easing >= 5 && easing <= 15 && TopCam::Blend(kCam) == 0.0f, "turned off: eases out");
            Cheats::SetCameraDistance(2.0f);
            CpuContext x = p;
            x.fpr[1].d = 40.0;
            BasaraCheats_BeforePerspective(&x);
            const double wide = 2.0 * std::atan(2.0 * std::tan(20.0 * kDeg)) / kDeg;
            Check(Near(x.fpr[1].d, wide, 1e-3), "top-down off: the camera distance widens the view");
            // Through a skill shot it keeps widening; a scripted event takes the game's view at once, and the
            // wider view eases back in after it.
            auto fovNow = [&] {
                CpuContext l = LookAtContext(kCam);
                BasaraTopCam_BeforeLookAt(&l);
                CpuContext y = p;
                y.fpr[1].d = 40.0;
                BasaraCheats_BeforePerspective(&y);
                return y.fpr[1].d;
            };
            ppc::W32(kCam + 0x24u, 1);
            ppc::W32(kCam + 0x28u, kTable + 0x204u);
            Check(Near(fovNow(), keepSkills ? wide : 40.0, 1e-3), "skill shot: the camera distance as set");
            ppc::W32(kCam + 0x28u, kTable + 0x3F4u);  // keyframes in no character's table
            Check(fovNow() == 40.0, "scripted event: the game's view at once");
            ppc::W32(kCam + 0x24u, 0);
            Sleep();
            const double back = fovNow();
            Check(keepSkills ? back > 40.0 && back < wide - 5.0 : Near(back, wide, 1e-3),
                  "after an event: the wider view eases back in (at once with keep skills off)");
            Settle(kCam, 16);
            Check(Near(fovNow(), wide, 1e-3), "eased back in");
        }
    }
    std::printf("%s (%d failures)\n", g_failures == 0 ? "OK" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
