// VRoidWetness.dll - additions to VRoid Avatar for Subnautica 2, version 1.1.1: per-material wetness settings, and
// showing the whole avatar while Scripts/thirdperson.lua has moved the camera behind it.
//
// VRoidAvatar.dll is closed and ships unmodified. This DLL patches six places in the loaded copy, in memory,
// after checking that it is exactly the build these addresses were taken from. On any other build it does nothing.
//
//   calc      (material, wetness) -> brightness, roughness, sheen, normal strength; replaced by calcHook
//   frame     pushes those values to the game every frame; wrapped by frameHook, which adds the rest
//   mode      picks the "Opaque"/"Mask" engine material; modeHook can pick "Blend" for transparency
//   gravity   the acceleration of one hair/cloth joint; gravityStub scales it by how wet the joint is
//   perspective, primitive   what the game says about first person; see the view section
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

// ---- layout of VRoidAvatar.dll 1.1.1 ----

constexpr DWORD kTimeStamp = 0x6b2db827, kImageSize = 0xe8000;

struct Fabric {  // 0x90 bytes
    const char *id, *label, *group;
    double dryRoughness, wetRoughness, wetBrightness, metallic, sheen;
    int64_t weave;
    double weaveDepth, normal, unused1, unused2, uptake, density, dryingSeconds, stiffness, drag;
};
static_assert(sizeof(Fabric) == 0x90);

struct Look { double brightness, roughness, sheen, normal; };

struct PartState {  // 0x40 bytes: what the mod last sent to the game for one mesh part
    void *material;
    bool lit;  // false: the unlit fallback material, which has none of our parameters
    double brightness, roughness, sheen, normal, unused;
    int texture;
};
static_assert(sizeof(PartState) == 0x40);

template <class T> struct Span { T *first, *last, *cap; size_t size() const { return last - first; } };

constexpr size_t kFabrics = 26;
constexpr uintptr_t kFabricList = 0x23bc0, kCalc = 0x23d60, kFrame = 0x4c7e0, kCreate = 0x4d570,
                    kMakeWide = 0x48f30, kName = 0x4c500, kInvoke = 0x3bdf0, kAskBool = 0x47cd0, kFindValue = 0x39610;
constexpr uintptr_t kPartStates = 0xd9980, kPartFabrics = 0xd96b0, kPartWetness = 0xd9830, kPartMeshes = 0xd9630,
                    kMaterials = 0xd95d0;

struct Site { uintptr_t rva; unsigned char original[8]; size_t size; unsigned char opcode; };
constexpr Site kSites[] = {
    {0x4c963, {0xe8, 0xf8, 0x73, 0xfd, 0xff}, 5, 0xe8},                    // call calc
    {0x52421, {0xe8, 0xba, 0xa3, 0xff, 0xff}, 5, 0xe8},                    // call frame
    {0x4d65a, {0xe8, 0xd1, 0xb8, 0xff, 0xff}, 5, 0xe8},                    // call makeWide
    {0x2e5fa, {0x66, 0x0f, 0x10, 0xe5, 0x66, 0x0f, 0xef, 0xc9}, 8, 0xe9},  // movupd xmm4,xmm5; pxor xmm1,xmm1
    {0x52300, {0xe8, 0xcb, 0x59, 0xff, 0xff}, 5, 0xe8},                    // call askBool(GetCurrentPlayerPerspective)
    {0x524e2, {0xe8, 0x29, 0x71, 0xfe, 0xff}, 5, 0xe8},                    // call findValue(FirstPersonPrimitiveType)
};
constexpr int kSiteCount = sizeof kSites / sizeof *kSites;

char *g_base;
Fabric *g_fabrics;
std::wstring g_dir;

template <class F> F fn(uintptr_t rva) { return reinterpret_cast<F>(g_base + rva); }
template <class T> T &global(uintptr_t rva) { return *reinterpret_cast<T *>(g_base + rva); }

void logLine(const char *format, ...) {
    FILE *f = _wfopen((g_dir + L"VRoidWetness.log").c_str(), L"a");
    if (!f) return;
    va_list args;
    va_start(args, format);
    vfprintf(f, format, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

// ---- settings ----

enum { Roughness, Metallic, Specular, Darkening, Transparency, Gravity, kSettings };
struct Setting { const char *name; double max; };
constexpr Setting kSetting[kSettings] = {{"roughness", 1}, {"metallic", 1},     {"specular", 2},
                                         {"darkening", 1}, {"transparency", 1}, {"gravity", 5}};
using Settings = double[kSettings];

Settings g_defaults[kFabrics], g_settings[kFabrics];
uint64_t g_fileStamp, g_nextCheck;

const char kHeader[] =
    "; Wetness settings for each material option of the VRoid Avatar mod.\n"
    ";\n"
    "; Every value is the FULLY WET look; the material fades between dry and wet by itself.\n"
    "; Save this file while the game runs and the change shows within a second.\n"
    "; Remove a line to use its default. Delete the file to get all defaults back.\n"
    ";\n"
    "; roughness     0 = mirror-like wet shine, 1 = no shine\n"
    "; metallic      0 = not metal, 1 = metal\n"
    "; specular      strength of highlights: 0 = none, 1 = same as dry, up to 2\n"
    "; darkening     0 = same colour as dry, 1 = black\n"
    "; transparency  0 = solid, 1 = invisible\n"
    "; gravity       pull on wet hair and cloth: 0 = weightless, 1 = normal, up to 5\n"
    ";               (only parts that swing have any physics to change)\n";

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string defaultFile() {
    std::string out = kHeader;
    for (size_t i = 0; i < kFabrics; i++) {
        out += std::string("\n; ") + g_fabrics[i].label + "\n[" + g_fabrics[i].id + "]\n";
        for (int s = 0; s < kSettings; s++) {
            char line[64];
            snprintf(line, sizeof line, "%-12s = %.4g\n", kSetting[s].name, g_defaults[i][s]);
            out += line;
        }
    }
    return out;
}

void parse(const std::string &text, Settings *out) {
    memcpy(out, g_defaults, sizeof g_defaults);
    int section = -1, number = 0;
    for (size_t at = text.compare(0, 3, "\xef\xbb\xbf") ? 0 : 3; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        number++;
        line = trim(line.substr(0, line.find_first_of(";#")));
        if (line.empty()) continue;
        if (line[0] == '[') {
            std::string id = trim(line.substr(1, line.find(']') - 1));
            section = -1;
            for (size_t i = 0; i < kFabrics; i++)
                if (id == g_fabrics[i].id) section = int(i);
            if (section < 0) logLine("wetness.ini line %d: there is no material called '%s'", number, id.c_str());
            continue;
        }
        size_t eq = line.find('=');
        std::string key = trim(line.substr(0, eq)), value = eq == std::string::npos ? "" : trim(line.substr(eq + 1));
        int setting = -1;
        for (int s = 0; s < kSettings; s++)
            if (key == kSetting[s].name) setting = s;
        double v = 0;
        auto [stop, error] = std::from_chars(value.data(), value.data() + value.size(), v);
        if (setting < 0 || error != std::errc() || stop != value.data() + value.size() || !std::isfinite(v)) {
            logLine("wetness.ini line %d: cannot use '%s'", number, line.c_str());
            continue;
        }
        if (section < 0) continue;  // the unknown section was already reported
        double limited = std::clamp(v, 0.0, kSetting[setting].max);
        if (limited != v)
            logLine("wetness.ini line %d: %s must be 0 to %g, using %g", number, key.c_str(), kSetting[setting].max, limited);
        out[section][setting] = limited;
    }
}

extern "C" {
// Read by gravityStub. The table has one entry per Fabric, spaced like the Fabric list itself.
__attribute__((used)) double g_gravity[kFabrics * sizeof(Fabric) / sizeof(double)];
__attribute__((used)) double *g_gravityTable = g_gravity;
__attribute__((used)) Fabric *g_gravityFabrics;
__attribute__((used)) void *g_gravityReturn;
void gravityStub();
}

void applySettings(const Settings *next) {
    memcpy(g_settings, next, sizeof g_settings);
    for (size_t i = 0; i < kFabrics; i++) g_gravity[i * sizeof(Fabric) / sizeof(double)] = g_settings[i][Gravity] - 1;
}

void loadSettings() {
    std::wstring path = g_dir + L"wetness.ini";
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) return;
        if (FILE *f = _wfopen(path.c_str(), L"w")) {
            fputs(defaultFile().c_str(), f);
            fclose(f);
        }
        applySettings(g_defaults);
        g_fileStamp = 0;
        return;
    }
    uint64_t stamp = (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime) ^ info.nFileSizeLow;
    if (stamp == g_fileStamp) return;
    FILE *f = _wfopen(path.c_str(), L"rb");
    if (!f) return;  // still being saved; try again next time
    std::string text;
    char buffer[4096];
    for (size_t n; (n = fread(buffer, 1, sizeof buffer, f)) > 0;) text.append(buffer, n);
    fclose(f);
    if (text.empty() && info.nFileSizeLow) return;
    Settings next[kFabrics];
    parse(text, next);
    applySettings(next);
    g_fileStamp = stamp;
    logLine("wetness.ini loaded");
}

// ---- look ----

double smooth(double t) { t = std::clamp(t, 0.0, 1.0); return t * t * (3 - 2 * t); }
double film(double wetness) { return smooth(wetness * 2.2); }     // a film of water: shine appears early
double soak(double wetness) { return smooth(wetness * 1.25); }    // water inside: colour changes later
double mix(double a, double b, double t) { return a + (b - a) * t; }

const double *settingsOf(const Fabric *fabric) {
    size_t offset = reinterpret_cast<const char *>(fabric) - reinterpret_cast<const char *>(g_fabrics);
    return offset < kFabrics * sizeof(Fabric) ? g_settings[offset / sizeof(Fabric)] : nullptr;
}

Look *calcHook(Look *out, const Fabric *fabric, double wetness) {
    const double *set = settingsOf(fabric);
    double wetRoughness = set ? set[Roughness] : fabric->wetRoughness;
    double wetBrightness = set ? 1 - set[Darkening] : fabric->wetBrightness;
    out->brightness = mix(1, wetBrightness, soak(wetness));
    out->roughness = mix(fabric->dryRoughness, wetRoughness, film(wetness));
    out->sheen = fabric->sheen * (1 - film(wetness));
    out->normal = 1 - 0.45 * soak(wetness) * (fabric->uptake > 0.3 ? 1 : 0.3);
    return out;
}

struct Name { uint64_t value; };
struct VectorArgs { Name name; float r, g, b, a; };
static_assert(sizeof(VectorArgs) == 0x18);

void invoke(void *object, const wchar_t *function, void *args, size_t size) {
    fn<void (*)(void *, const wchar_t *, void *, size_t)>(kInvoke)(object, function, args, size);
}
Name name(const wchar_t *text) { return *fn<Name *(*)(const wchar_t *)>(kName)(text); }
#pragma pack(push, 4)
struct ScalarParams { Name name; float value; };  // 12 bytes, as the engine declares it
#pragma pack(pop)
static_assert(sizeof(ScalarParams) == 12);

void setScalar(void *material, const wchar_t *parameter, double value) {
    ScalarParams args{name(parameter), float(value)};
    invoke(material, L"SetScalarParameterValue", &args, sizeof args);
}

struct Sent {  // what we last sent for one part, on top of PartState
    bool blend = false;
    double metallic = -1, specular = 1, specularBase = -1, alpha = 1, brightness = -1;
};
std::vector<Sent> g_sent;
bool g_makeBlend, g_blendMissing, g_specularMissing, g_extrasFailed;
constexpr double kStep = 0.004;  // the mod's own threshold for a change worth sending

void *modeHook(void *out, const wchar_t *mode) {
    return fn<void *(*)(void *, const wchar_t *)>(kMakeWide)(out, g_makeBlend ? L"Blend" : mode);
}

void createPart(int part, bool blend) {
    g_makeBlend = blend;
    try {
        fn<void (*)(int)>(kCreate)(part);
    } catch (...) {
        g_makeBlend = false;
        throw;
    }
    g_makeBlend = false;
}

double opacity(const double *set, double wetness) { return 1 - set[Transparency] * soak(wetness); }

// A solid engine material cannot fade, so a part is given a blended one only while it is actually see-through.
void beforeFrame(size_t parts) {
    auto *states = global<Span<PartState>>(kPartStates).first;
    auto *fabrics = global<Span<Fabric *>>(kPartFabrics).first;
    auto *wetness = global<Span<double>>(kPartWetness).first;
    if (g_sent.size() != parts) g_sent.assign(parts, {});
    for (size_t i = 0; i < parts; i++) {
        if (states[i].brightness < 0) g_sent[i] = {};  // the mod just created this part's material
        const double *set = settingsOf(fabrics[i]);
        if (!set || !states[i].material || !states[i].lit || g_blendMissing) continue;
        bool blend = opacity(set, wetness[i]) < 1 - kStep;
        if (blend == g_sent[i].blend) continue;
        createPart(int(i), blend);
        if (blend && !states[i].lit) {
            g_blendMissing = true;
            logLine("transparency: this version of the game has no blended material, so parts stay solid");
            createPart(int(i), false);
            blend = false;
        }
        g_sent[i] = {};
        g_sent[i].blend = blend;
    }
}

void afterFrame(size_t parts) {
    auto *states = global<Span<PartState>>(kPartStates).first;
    auto *fabrics = global<Span<Fabric *>>(kPartFabrics).first;
    auto *wetness = global<Span<double>>(kPartWetness).first;
    for (size_t i = 0; i < parts; i++) {
        PartState &state = states[i];
        const double *set = settingsOf(fabrics[i]);
        if (!set || !state.material || !state.lit) continue;
        Sent &sent = g_sent[i];
        if (sent.metallic < 0) sent.metallic = fabrics[i]->metallic;  // set by the mod at creation

        double metallic = mix(fabrics[i]->metallic, set[Metallic], film(wetness[i]));
        if (std::abs(metallic - sent.metallic) > kStep) {
            setScalar(state.material, L"MetallicFactor", metallic);
            sent.metallic = metallic;
        }

        double specular = mix(1, set[Specular], film(wetness[i]));
        if (std::abs(specular - sent.specular) > kStep && !g_specularMissing) {
            if (sent.specularBase < 0) {
                ScalarParams args{name(L"SpecularFactor"), 0};
                invoke(state.material, L"K2_GetScalarParameterValue", &args, sizeof args);
                sent.specularBase = args.value;
            }
            if (sent.specularBase > 0) {
                setScalar(state.material, L"SpecularFactor", specular * sent.specularBase);
                sent.specular = specular;
            } else {
                g_specularMissing = true;
                logLine("specular: this version of the game's material has no such input, so it has no effect");
            }
        }

        if (sent.blend) {
            double alpha = opacity(set, wetness[i]);
            // The mod sends the colour with alpha 1 whenever the brightness changes, so follow it each time.
            if (std::abs(alpha - sent.alpha) > kStep || state.brightness != sent.brightness) {
                int material = *reinterpret_cast<int *>(global<char *>(kPartMeshes) + i * 0x38);
                const float *tint = reinterpret_cast<float *>(global<char *>(kMaterials) + material * 0x48 + 0x28);
                float b = float(state.brightness);
                VectorArgs args{name(L"BaseColorFactor"), tint[0] * b, tint[1] * b, tint[2] * b, float(alpha)};
                invoke(state.material, L"SetVectorParameterValue", &args, sizeof args);
                sent.alpha = alpha;
                sent.brightness = state.brightness;
            }
        }
    }
}

void frameHook() {
    uint64_t now = GetTickCount64();
    if (now >= g_nextCheck) {
        g_nextCheck = now + 1000;
        loadSettings();
    }
    // Trouble in our additions must not switch off the avatar, which is what the mod does with an exception.
    auto guarded = [](void (*step)(size_t)) {
        if (g_extrasFailed) return;
        try {
            step(global<Span<PartState>>(kPartStates).size());
        } catch (...) {
            g_extrasFailed = true;
            logLine("the game refused a material change; metallic, specular and transparency are off until restart");
        }
    };
    guarded(beforeFrame);
    fn<void (*)()>(kFrame)();
    guarded(afterFrame);
}

// ---- view ----

// In first person the mod shrinks the avatar's head away and draws the avatar as a first-person object. The game
// does not know about our third-person camera and still reports first person, so answer for it while that is on.
bool g_thirdPerson;

bool perspectiveHook(void *character, const wchar_t *function, bool fallback) {
    return g_thirdPerson || fn<bool (*)(void *, const wchar_t *, bool)>(kAskBool)(character, function, fallback);
}

uint8_t *primitiveHook(void *mesh, const wchar_t *property) {
    static uint8_t ordinary;
    uint8_t *value = fn<uint8_t *(*)(void *, const wchar_t *)>(kFindValue)(mesh, property);
    ordinary = 0;
    return value && g_thirdPerson ? &ordinary : value;
}

// ---- patching ----

// In the joint loop: rbx = joint (soaked-in water at +48, surface water at +50, both 0..1), [rsp+c8] = its Fabric,
// xmm5 = acceleration. rax, xmm1 and xmm4 are free here. xmm5 *= 1 + max(water) * (gravity - 1).
asm(R"(
    .text
    .globl gravityStub
gravityStub:
    movsd   0x48(%rbx), %xmm1
    maxsd   0x50(%rbx), %xmm1
    movq    0xc8(%rsp), %rax
    subq    g_gravityFabrics(%rip), %rax
    cmpq    $0xea0, %rax
    jae     1f
    addq    g_gravityTable(%rip), %rax
    mulsd   (%rax), %xmm1
    addsd   2f(%rip), %xmm1
    mulsd   %xmm1, %xmm5
1:  movupd  %xmm5, %xmm4
    pxor    %xmm1, %xmm1
    jmp     *g_gravityReturn(%rip)
    .balign 8
2:  .double 1.0
)");
static_assert(kFabrics * sizeof(Fabric) == 0xea0);

// A page close enough to the mod for a 32-bit jump.
unsigned char *allocateNear(char *base) {
    for (uintptr_t distance = 0x100000; distance < 0x70000000; distance += 0x10000)
        for (uintptr_t at : {uintptr_t(base) + distance, uintptr_t(base) - distance})
            if (void *p = VirtualAlloc(reinterpret_cast<void *>(at & ~uintptr_t(0xffff)), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
                return static_cast<unsigned char *>(p);
    return nullptr;
}

bool install() {
    HMODULE module = GetModuleHandleW(L"VRoidAvatar.dll");
    if (!module) return logLine("VRoidAvatar.dll is not loaded"), false;
    char *base = reinterpret_cast<char *>(module);
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    bool known = nt->FileHeader.TimeDateStamp == kTimeStamp && nt->OptionalHeader.SizeOfImage == kImageSize;
    static unsigned char *thunks;
    if (known && base == g_base && thunks && !memcmp(base + kSites[0].rva, thunks + 0x100, 5))
        return logLine("mods were reloaded; still running"), true;
    for (const Site &site : kSites) known = known && !memcmp(base + site.rva, site.original, site.size);
    if (!known) return logLine("this VRoidAvatar.dll is not version 1.1.1; wetness settings and third person avatar are off"), false;

    thunks = allocateNear(base);
    if (!thunks) return logLine("no memory near VRoidAvatar.dll; wetness settings and third person avatar are off"), false;
    g_base = base;
    g_fabrics = fn<Span<Fabric> *(*)()>(kFabricList)()->first;
    g_gravityFabrics = g_fabrics;
    g_gravityReturn = base + kSites[3].rva + kSites[3].size;
    for (size_t i = 0; i < kFabrics; i++) {
        const Fabric &f = g_fabrics[i];
        const Settings d = {f.wetRoughness, f.metallic, 1, 1 - f.wetBrightness, 0, 1};
        memcpy(g_defaults[i], d, sizeof d);
    }
    applySettings(g_defaults);
    g_fileStamp = 0;
    g_sent.clear();
    loadSettings();

    void *targets[kSiteCount] = {reinterpret_cast<void *>(calcHook), reinterpret_cast<void *>(frameHook),
                        reinterpret_cast<void *>(modeHook), reinterpret_cast<void *>(gravityStub),
                        reinterpret_cast<void *>(perspectiveHook), reinterpret_cast<void *>(primitiveHook)};
    unsigned char patches[kSiteCount][8];
    for (int i = 0; i < kSiteCount; i++) {
        unsigned char *thunk = thunks + i * 16;  // jmp [rip+0]; address
        const unsigned char jump[6] = {0xff, 0x25};
        memcpy(thunk, jump, 6);
        memcpy(thunk + 6, &targets[i], 8);
        int32_t offset = int32_t(thunk - reinterpret_cast<unsigned char *>(base + kSites[i].rva + 5));
        memset(patches[i], 0x90, 8);
        patches[i][0] = kSites[i].opcode;
        memcpy(patches[i] + 1, &offset, 4);
    }
    memcpy(thunks + 0x100, patches[0], 5);
    DWORD old;
    VirtualProtect(thunks, 0x1000, PAGE_EXECUTE_READ, &old);
    DWORD textSize = 0xb3000;
    if (!VirtualProtect(base + 0x1000, textSize - 0x1000, PAGE_EXECUTE_READWRITE, &old))
        return logLine("Windows did not allow the change; wetness settings and third person avatar are off"), false;
    for (int i = 0; i < kSiteCount; i++) memcpy(base + kSites[i].rva, patches[i], kSites[i].size);
    VirtualProtect(base + 0x1000, textSize - 0x1000, old, &old);
    FlushInstructionCache(GetCurrentProcess(), base + 0x1000, textSize - 0x1000);
    logLine("ready");
    return true;
}

}  // namespace

// Called once from Scripts/main.lua, after VRoidAvatar.dll is loaded and before its first tick.
extern "C" __declspec(dllexport) int wetness_init(void *) {
    // Lua may unload its libraries when mods are reloaded, but the patched mod keeps calling into this one.
    HMODULE self;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&wetness_init), &self);
    std::wstring path(32768, 0);
    path.resize(GetModuleFileNameW(self, path.data(), DWORD(path.size())));
    g_dir = path.substr(0, path.find_last_of(L"\\/") + 1);
    DeleteFileW((g_dir + L"VRoidWetness.log").c_str());
    try {
        install();
    } catch (...) {
        logLine("unexpected problem while starting");
    }
    return 0;  // no Lua results
}

// Called from Scripts/thirdperson.lua, on the game thread, when the camera moves out of or back into the head.
extern "C" __declspec(dllexport) int view_third(void *) { g_thirdPerson = true; return 0; }
extern "C" __declspec(dllexport) int view_first(void *) { g_thirdPerson = false; return 0; }
