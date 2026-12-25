// Runs the real, patched VRoidAvatar.dll against a fake engine. Usage: test.exe <VRoidAvatar.dll>; run in an empty folder.
#include "../src/wetness.cpp"
#include <map>
#include <set>

int failures = 0;
#define CHECK(x) do { if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
bool near_(double a, double b, double e = 1e-6) { return std::abs(a - b) < e; }

struct Object { void *pad[2]; void *cls; std::wstring path; std::map<std::wstring, float> scalars; std::vector<float> color; };
struct Function { std::wstring name; uint16_t size; };
std::map<std::wstring, Object *> objects;
std::map<std::wstring, Function *> functions;
std::vector<std::wstring> names{L"None"};
std::vector<std::wstring> creations;
bool blendExists = true, specularExists = true, breakScalar = false;
char klass[64];

Object *fakeFind(void *, const wchar_t *path, bool, bool) {
    std::wstring p = path;
    if (p.find(L"MI_") != p.npos && p.find(L"Blend") != p.npos && !blendExists) return nullptr;
    auto &o = objects[p];
    if (!o) o = new Object{{}, klass, p, {}, {}};
    return o;
}
void *fakeRoot(void *) { return nullptr; }
uint16_t *fakeSize(Function *f) { static uint16_t wrong = 200; return breakScalar && f->name == L"SetScalarParameterValue" ? &wrong : &f->size; }
Function *fakeFunction(void *, const wchar_t *n) {
    static const std::map<std::wstring, int> sizes{{L"GetCurrentPlayerPerspective", 1}, {L"Conv_StringToName", 0x18}, {L"MakeSoftObjectPath", 0x30},
        {L"Conv_SoftObjPathToSoftObjRef", 0x48}, {L"LoadAsset_Blocking", 0x30}, {L"CreateDynamicMaterialInstance", 0x20},
        {L"SetScalarParameterValue", 12}, {L"K2_GetScalarParameterValue", 12}, {L"SetVectorParameterValue", 0x18},
        {L"SetTextureParameterValue", 0x10}, {L"K2_GetTextureParameterValue", 0x10}};
    auto it = sizes.find(n);
    if (it == sizes.end()) { printf("  (engine asked for %ls)\n", n); return nullptr; }
    auto &f = functions[n];
    if (!f) f = new Function{n, uint16_t(it->second)};
    return f;
}
void fakeEvent(Object *o, Function *f, char *p) {
    auto nm = [&] { return names.at(*(uint64_t *)p); };
    if (f->name == L"GetCurrentPlayerPerspective") *p = 0;
    else if (f->name == L"Conv_StringToName") {
        std::wstring s = *(wchar_t **)p;
        size_t i = std::find(names.begin(), names.end(), s) - names.begin();
        if (i == names.size()) names.push_back(s);
        *(uint64_t *)(p + 0x10) = i;
    } else if (f->name == L"MakeSoftObjectPath") *(Object **)(p + 0x10) = fakeFind(nullptr, *(wchar_t **)p, false, false);
    else if (f->name == L"Conv_SoftObjPathToSoftObjRef") *(Object **)(p + 0x20) = *(Object **)p;
    else if (f->name == L"LoadAsset_Blocking") *(Object **)(p + 0x28) = *(Object **)p;
    else if (f->name == L"CreateDynamicMaterialInstance") {
        auto *source = *(Object **)(p + 8);
        creations.push_back(source->path);
        auto *m = new Object{{}, klass, source->path, {}, {}};
        if (specularExists) m->scalars[L"SpecularFactor"] = 1;
        *(Object **)(p + 0x18) = m;
    } else if (f->name == L"SetScalarParameterValue") o->scalars[nm()] = *(float *)(p + 8);
    else if (f->name == L"K2_GetScalarParameterValue") *(float *)(p + 8) = o->scalars.count(nm()) ? o->scalars[nm()] : 0;
    else if (f->name == L"K2_GetTextureParameterValue") *(void **)(p + 8) = o;
    else if (f->name == L"SetVectorParameterValue" && nm() == L"BaseColorFactor") o->color.assign((float *)(p + 8), (float *)(p + 24));
}

void write(const char *text) {
    FILE *f = fopen("wetness.ini", "w"); fputs(text, f); fclose(f);
    g_fileStamp = 0; g_nextCheck = 0;
}
template <class T> void setSpan(uintptr_t rva, std::vector<T> &v) { global<Span<T>>(rva) = {v.data(), v.data() + v.size(), v.data() + v.size()}; }

// Enters the mod's code at the patched instruction with a known joint and acceleration; leaves through a pad.
double gravityAt(const Fabric *f, double soaked, double surface, double acceleration) {
    double joint[16] = {}; joint[9] = soaked; joint[10] = surface;
    void *entry = g_base + kSites[3].rva, *saved = g_gravityReturn;
    double out = 0, viaXmm4 = 0;
    asm volatile("leaq 1f(%%rip), %%rax\n movq %%rax, g_gravityReturn(%%rip)\n"
                 "subq $0x200, %%rsp\n movq %[f], 0xc8(%%rsp)\n movapd %[a], %%xmm5\n jmp *%[e]\n"
                 "1: addq $0x200, %%rsp\n movapd %%xmm5, %[o]\n movapd %%xmm4, %[p]"
                 : [o] "=&x"(out), [p] "=&x"(viaXmm4)
                 : [f] "r"(f), "b"(joint), [e] "r"(entry), [a] "x"(acceleration)
                 : "rax", "xmm1", "xmm4", "xmm5", "memory", "cc");
    g_gravityReturn = saved;
    CHECK(out == viaXmm4);
    return out;
}

int main(int, char **argv) {
    setbuf(stdout, nullptr);
    DeleteFileW(L"wetness.ini");
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) return printf("cannot load %s: %lu\n", argv[1], GetLastError()), 2;
    // The mod's own results, before patching.
    char *base = (char *)dll;
    auto *list = ((Span<Fabric> * (*)()) (base + kFabricList))();
    CHECK(list->size() == kFabrics);
    std::vector<Look> expected;
    for (auto *f = list->first; f != list->last; f++)
        for (double w = -.1; w < 1.15; w += .01) {
            Look l; ((void (*)(Look *, Fabric *, double))(base + kCalc))(&l, f, w); expected.push_back(l);
        }

    wetness_init(nullptr);
    CHECK(g_base == base);
    CHECK((unsigned char)base[kSites[0].rva] == 0xe8 && memcmp(base + kSites[0].rva, kSites[0].original, 5));
    unsigned char after[5]; memcpy(after, base + kSites[0].rva, 5);
    wetness_init(nullptr);  // a Lua reload must be harmless
    CHECK(!memcmp(after, base + kSites[0].rva, 5));

    // Default file: written, reads back as the defaults, and gives exactly the mod's own look.
    Settings reread[kFabrics];
    parse(defaultFile(), reread);
    for (size_t i = 0; i < kFabrics; i++) for (int s = 0; s < kSettings; s++) CHECK(near_(reread[i][s], g_defaults[i][s]));
    CHECK(GetFileAttributesW(L"wetness.ini") != INVALID_FILE_ATTRIBUTES);
    CopyFileW(L"wetness.ini", L"wetness.default.ini", FALSE);
    size_t n = 0; double worst = 0;
    for (auto *f = list->first; f != list->last; f++)
        for (double w = -.1; w < 1.15; w += .01, n++) {
            Look l; calcHook(&l, f, w); Look &e = expected[n];
            worst = std::max({worst, std::abs(l.brightness - e.brightness), std::abs(l.roughness - e.roughness),
                              std::abs(l.sheen - e.sheen), std::abs(l.normal - e.normal)});
        }
    printf("%zu looks compared with the original, largest difference %g\n", n, worst);
    CHECK(worst < 1e-9);

    // Fake game with three parts: cotton, hair, metal.
    global<void *>(0xd9148) = (void *)fakeSize; global<void *>(0xd9158) = (void *)fakeFunction;
    global<void *>(0xd9138) = global<void *>(0xd9140) = (void *)fakeRoot; global<void *>(0xd9150) = (void *)fakeRoot; global<void *>(0xd9168) = (void *)fakeFind; global<void *>(0xd9170) = (void *)fakeEvent;
    global<void *>(0xd9518) = new Object{{}, klass, L"component", {}, {}};
    Fabric *F = list->first;
    std::vector<Fabric *> fabrics{F + 7, F + 4, F + 25};
    std::vector<double> wet{0, 0, 0};
    std::vector<PartState> states(3);
    std::vector<char> meshes(3 * 0x38), materials(3 * 0x48), textures(3 * 0x60);
    for (int i = 0; i < 3; i++) {
        *(int *)&meshes[i * 0x38] = i;
        float tint[4] = {1, .5f, .25f, 1}; memcpy(&materials[i * 0x48 + 0x28], tint, 16);
        *(int *)&textures[i * 0x60 + 0x38] = -1;
    }
    setSpan(kPartStates, states); setSpan(kPartFabrics, fabrics); setSpan(kPartWetness, wet);
    setSpan(kPartMeshes, meshes); setSpan(kMaterials, materials); setSpan(0xd94b0, textures);
    // The call to frame sits inside a huge function, so call its target the way the patch does.
    auto frame = [&] { int32_t d; memcpy(&d, base + kSites[1].rva + 1, 4); ((void (*)())(base + kSites[1].rva + 5 + d))(); };
    auto mat = [&](int i) -> Object & { return *(Object *)states[i].material; };
    auto createAll = [&] { for (int i = 0; i < 3; i++) fn<void (*)(int)>(kCreate)(i); };

    write(defaultFile().c_str());
    createAll();
    CHECK(states[0].material && states[0].lit && creations.size() == 3);
    printf("solid material: %ls\n", creations[0].c_str());
    wet = {1, 1, 1}; frame();
    CHECK(near_(mat(0).scalars[L"RoughnessFactor"], .25) && near_(mat(0).color.at(0), .6) && near_(mat(0).color.at(3), 1));
    CHECK(near_(mat(2).scalars[L"MetallicFactor"], 1) && near_(mat(0).scalars[L"MetallicFactor"], 0));
    CHECK(near_(mat(0).scalars[L"SpecularFactor"], 1) && creations.size() == 3);

    // Every setting, live, while wet.
    write("[cotton]\nroughness=0.1\nmetallic = 0.5 ; note\nspecular=1.5\ndarkening=0.8\ntransparency=0.5\ngravity=3\n[metal]\nmetallic=0.2\n");
    frame();
    printf("see-through material: %ls\n", creations.back().c_str());
    CHECK(creations.size() == 4 && creations.back().find(L"Blend") != std::wstring::npos && states[0].lit);
    CHECK(near_(mat(0).scalars[L"RoughnessFactor"], .1) && near_(mat(0).scalars[L"MetallicFactor"], .5));
    CHECK(near_(mat(0).scalars[L"SpecularFactor"], 1.5));
    CHECK(near_(mat(0).color.at(0), .2) && near_(mat(0).color.at(1), .1) && near_(mat(0).color.at(3), .5));
    CHECK(near_(mat(2).scalars[L"MetallicFactor"], .2) && near_(mat(1).scalars[L"RoughnessFactor"], F[4].wetRoughness));

    // Drying: values fade back, and the part returns to a solid material.
    for (double w = 1; w > 0; w -= .01) { wet = {w, w, w}; frame(); CHECK(near_(mat(0).color.at(3), creations.size() == 4 ? 1 - .5 * soak(w) : 1, .0041)); }
    wet = {0, 0, 0}; frame();
    CHECK(creations.size() == 5 && creations.back() == creations[0]);
    CHECK(near_(mat(0).scalars[L"RoughnessFactor"], .88, .0041) && near_(mat(0).scalars[L"MetallicFactor"], 0, .0041));
    CHECK(near_(mat(0).scalars[L"SpecularFactor"], 1, .0041) && near_(mat(0).color.at(3), 1) && near_(mat(2).scalars[L"MetallicFactor"], 1, .0041));

    // Changing avatar while see-through starts from fresh materials.
    wet = {1, 1, 1}; frame(); CHECK(creations.size() == 6);
    createAll(); frame(); CHECK(creations.size() == 10 && near_(mat(0).color.at(3), .5) && near_(mat(0).scalars[L"MetallicFactor"], .5));

    // Gravity through the patched instruction.
    CHECK(near_(gravityAt(F + 7, 0, 0, 980), 980) && near_(gravityAt(F + 7, .5, 0, 980), 1960));
    CHECK(near_(gravityAt(F + 7, .5, 1, 980), 2940) && near_(gravityAt(F + 4, 1, 1, 980), 980));
    CHECK(near_(gravityAt((Fabric *)&wet, 1, 1, 980), 980));

    // Third person: go through the patched calls themselves.
    auto patched = [&](int site) { int32_t d; memcpy(&d, base + kSites[site].rva + 1, 4); return base + kSites[site].rva + 5 + d; };
    auto ask = (bool (*)(void *, const wchar_t *, bool))patched(4);
    auto find = (uint8_t *(*)(void *, const wchar_t *))patched(5);
    static uint8_t primitive = 1;
    global<void *>(0xd9150) = (void *)(void *(*)(void *, const wchar_t *))[](void *, const wchar_t *) -> void * { return &primitive; };
    CHECK(!ask(states[0].material, L"GetCurrentPlayerPerspective", true) && *find(states[0].material, L"x") == 1);
    view_third(nullptr);
    CHECK(ask(states[0].material, L"GetCurrentPlayerPerspective", true) && *find(states[0].material, L"x") == 0 && primitive == 1);
    CHECK(!find(nullptr, L"x"));
    view_first(nullptr);
    CHECK(!ask(states[0].material, L"GetCurrentPlayerPerspective", true) && *find(states[0].material, L"x") == 1);
    global<void *>(0xd9150) = (void *)fakeRoot;

    // Bad input: reported, limited or ignored, never fatal.
    write("junk\n[nope]\ngravity=2\n[hair]\nroughness=abc\nroughness=7\nshine=1\ngravity=-1\nmetallic=nan\n[metal\n");
    frame();
    CHECK(near_(g_settings[4][Roughness], 1) && near_(g_settings[4][Gravity], 0) && near_(g_settings[4][Metallic], 0));
    CHECK(near_(g_settings[7][Transparency], 0));
    CHECK(near_(gravityAt(F + 4, 1, 1, 980), 0));

    // Deleting the file restores defaults and writes it again.
    DeleteFileW(L"wetness.ini"); g_nextCheck = 0; frame();
    CHECK(near_(g_settings[4][Gravity], 1) && GetFileAttributesW(L"wetness.ini") != INVALID_FILE_ATTRIBUTES);

    // A game without a blended material: stays on the lit solid one.
    blendExists = false; specularExists = false;
    global<void *>(0xd9410) = nullptr;  // forget the mod's cached materials
    global<void *>(0xd9418) = global<void *>(0xd9420) = base + 0xd9408; global<size_t>(0xd9428) = 0;
    createAll(); write("[cotton]\ntransparency=0.5\nspecular=0\n"); frame(); size_t count = creations.size(); frame();
    CHECK(states[0].lit && g_blendMissing && g_specularMissing && creations.size() == count && creations.back() == creations[0]);

    // An engine error in our additions is contained.
    write("[metal]\nmetallic=0.6\n"); breakScalar = true; g_extrasFailed = false;
    bool escaped = false;
    try { frame(); } catch (...) { escaped = true; }
    CHECK(g_extrasFailed && !escaped);

    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failures != 0);
}
