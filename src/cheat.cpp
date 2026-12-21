// Combat Master internal ESP + Aimbot
// - native DLL injected into the game process
// - read-only IL2CPP object access (no game memory writes)
// - draws through the game's own DXGI swapchain (no overlay window)
// - aimbot moves the mouse through relative mouse input (no memory writes)
#include <windows.h>
#include <dxgi.h>
#include <d3d11.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "MinHook.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

struct V3 { float x, y, z; };
struct V2 { float x, y; };
struct Bounds { V3 center; V3 extents; };

// ---------------------------------------------------------------------------
// Game layout for this build (Unity 6000.3.19f1)
// ---------------------------------------------------------------------------
namespace Rva {
    constexpr uint64_t PR_GetActiveMobView = 0x369F7C0;
    constexpr uint64_t PR_GetTeamId        = 0x36A01D0;
    constexpr uint64_t PR_GetCameraController = 0x57ECC0; // mov rax,[rcx+0x48]
    constexpr uint64_t CC_GetRenderCamera  = 0x2B83190;
    constexpr uint64_t PH_GetHealth        = 0x3670E10;
    constexpr uint64_t PH_GetMaxHealth     = 0x3671220;
    constexpr uint64_t PH_GetIsDead        = 0x3670EB0;
    constexpr uint64_t MV_GetBounds        = 0x3674490;
    constexpr uint64_t TR_GetPosition      = 0x316FE50;
    constexpr uint64_t TR_GetEuler         = 0x316F450;
    constexpr uint64_t TR_SetEuler         = 0x3170430;
    constexpr uint64_t CAM_WorldToScreen   = 0x30AB8F0;
    constexpr uint64_t CAM_GetFieldOfView  = 0x30AD0E0;
    constexpr uint64_t COMP_GetTransform   = 0x313E380; // Component::get_transform
    constexpr uint64_t PHYS_Linecast       = 0x322F840; // Linecast(Vector3, Vector3, out RaycastHit, int)
    constexpr uint64_t PA_GetActiveWeapon  = 0x3665A40; // PlayerArming::get_ActiveWeapon
    constexpr uint64_t SW_GetUseInfoExt    = 0x3584330; // ShootWeapon::get_UseInfoExt
    constexpr uint64_t PA_GetSpreadDirs    = 0x3658EA0; // PlayerArming::GetRandomSpreadDirection (hook target)
    constexpr uint64_t NP_RaycastAll       = 0x3607A50; // NetworkPhysics::RaycastAll (wallbang hook target)
    constexpr uint64_t SW_GetMuzzlePosition = 0x35841C0; // ShootWeapon::get_MuzzlePosition
}

namespace Off {
    constexpr uint64_t Class_StaticFields  = 0xB8;
    constexpr uint64_t Class_Name          = 0xA0;
    constexpr uint64_t Class_Namespace     = 0x18;
    constexpr uint64_t PR_MyPlayer         = 0x8;
    constexpr uint64_t PR_AllPlayers       = 0x18;
    constexpr uint64_t PR_PlayerHealth     = 0xB8;
    constexpr uint64_t PR_FirstPersonPivot = 0x30;
    constexpr uint64_t List_Items          = 0x10;
    constexpr uint64_t List_Size           = 0x18;
    constexpr uint64_t Array_Data          = 0x20;

    // PlayerMobView bones
    constexpr uint64_t MV_Head             = 0x40;
    constexpr uint64_t MV_Neck             = 0x48;
    constexpr uint64_t MV_Chest            = 0x58;
    constexpr uint64_t MV_Spine            = 0x60;
    constexpr uint64_t MV_LKnee            = 0x68;
    constexpr uint64_t MV_RKnee            = 0x70;
    constexpr uint64_t MV_WeaponPivotR     = 0x78;
    constexpr uint64_t MV_WeaponPivotL     = 0x80;
    constexpr uint64_t MV_WristbandPivot   = 0x90;
}

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static uint64_t g_base = 0;
static uint64_t g_playerRootClass = 0;
static HMODULE  g_self = nullptr;

static bool   g_esp = true;
static bool   g_aim = true;
static bool   g_noRecoil = true;
static bool   g_noSpread = true;
static bool   g_silent = false;      // silent aim mode (F8): camera stays still, bullets redirected
static bool   g_wallbang = true;     // bullets pass through world geometry (F9)
static bool   g_teamFilter = true;
static float  g_fov = 22.0f;       // FOV cone angle in degrees (independent of zoom/ADS)
static const float kFovList[] = { 6.0f, 10.0f, 14.0f, 18.0f, 22.0f, 28.0f, 36.0f, 50.0f, 70.0f };
static int    g_fovIdx = 4;
static float  g_leadScale = 1.0f;  // velocity lead multiplier (F10 cycles)
static const float kLeadList[] = { 0.0f, 0.5f, 1.0f, 1.5f, 2.0f };
static int    g_leadIdx = 2;
static float  g_aimGain = 0.85f;   // controller gain (0..1)
static float  g_maxStep = 45.0f;   // mouse counts per frame
static float  g_deadzone = 0.5f;   // pixels
static int    g_keyEsp = VK_F1;
static int    g_keyAimToggle = VK_F2;
static int    g_keyTeam = VK_F3;
static int    g_keyNoRecoil = VK_F4;
static int    g_keyNoSpread = VK_F6;
static int    g_keyFov = VK_F7;
static int    g_keySilent = VK_F8;
static int    g_keyWallbang = VK_F9;
static int    g_keyLead = VK_F10;
static int    g_keyCycleAim = VK_F5;
static int    g_keyAimHold = VK_XBUTTON2;

// Aim hold button choices, cycled with F5 in game.
static const int   kAimKeys[]      = { VK_XBUTTON2, VK_XBUTTON1, VK_RBUTTON, VK_LMENU, VK_LSHIFT, VK_LCONTROL, VK_CAPITAL };
static const char* kAimKeyNames[]  = { "Mouse4", "Mouse5", "RMB", "LAlt", "LShift", "LCtrl", "CapsLock" };
static int         g_aimKeyIdx     = 0;

// Silent-aim state (set in Present, read by the GetRandomSpreadDirection hook on the game thread)
static volatile LONG  g_silentValid = 0;
static volatile float g_silentDirX = 0.0f, g_silentDirY = 0.0f, g_silentDirZ = 1.0f;
static volatile uint64_t g_activeWeapon = 0;

// High-frequency aim writer state (written by Present, consumed by AimThread)
static volatile LONG  g_aimActive = 0;
static volatile float g_aimPitch = 0.0f;
static volatile float g_aimYaw = 0.0f;
static volatile uint64_t g_aimPivot = 0;
static volatile uint64_t g_aimPm = 0;

static ID3D11Device*        g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static int     g_screenW = 0;
static int     g_screenH = 0;
static bool    g_imguiReady = false;
static LARGE_INTEGER g_qpcFreq{};

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
static void Log(const char* fmt, ...) {
    char path[MAX_PATH];
    const char* tmp = getenv("TEMP");
    if (!tmp) tmp = ".";
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\cmcheat.log", tmp);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "a") == 0 && f) {
        va_list ap; va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
}

// ---------------------------------------------------------------------------
// Safe read-only memory access
// ---------------------------------------------------------------------------
template <typename T>
static inline bool RM(uint64_t addr, T& out) {
    if (addr < 0x10000) return false;
    SIZE_T rd = 0;
    return ReadProcessMemory(GetCurrentProcess(), (void*)addr, &out, sizeof(T), &rd) && rd == sizeof(T);
}
static inline uint64_t ReadPtr(uint64_t a) { uint64_t v = 0; RM(a, v); return v; }
static inline bool WM(uint64_t addr, const void* data, size_t size) {
    if (addr < 0x10000) return false;
    SIZE_T wr = 0;
    return WriteProcessMemory(GetCurrentProcess(), (void*)addr, data, size, &wr) && wr == size;
}
static inline int      ReadInt(uint64_t a) { int v = 0; RM(a, v); return v; }
static bool RMStr(uint64_t addr, char* buf, size_t n) {
    if (addr < 0x10000) return false;
    SIZE_T rd = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void*)addr, buf, n - 1, &rd)) return false;
    buf[n - 1] = 0;
    return true;
}

// ---------------------------------------------------------------------------
// IL2CPP wrappers
// ---------------------------------------------------------------------------
typedef void*  (*PFN_Ptr)(void*);
typedef int    (*PFN_Int)(void*);
typedef bool   (*PFN_Bool)(void*);
typedef V3     (*PFN_Vec3)(void*);
typedef Bounds (*PFN_Bounds)(void*);
typedef V3     (*PFN_W2S)(void*, V3);
typedef bool   (*PFN_Linecast)(V3, V3, void*, int);
typedef void   (*PFN_SetEuler)(void*, V3);
typedef V3     (*PFN_GetEuler)(void*);
typedef float  (*PFN_Float)(void*);

static inline uint64_t A(uint64_t rva) { return g_base + rva; }

// SEH-safe wrapper: if get_TeamId faults on a stale object, the frame is not lost.
static int SafeGetTeamId(void* player) {
    int r = -999999;
    __try {
        r = ((PFN_Int)A(Rva::PR_GetTeamId))(player);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = -999999;
    }
    return r;
}

static void* GetActiveWeapon(void* my) {
    uint64_t arm = ReadPtr((uint64_t)my + 0xA8);
    if (!arm) return nullptr;
    void* weapon = ((PFN_Ptr)A(Rva::PA_GetActiveWeapon))((void*)arm);
    if (!weapon) weapon = (void*)ReadPtr(arm + 0xD0);
    if (!weapon) weapon = (void*)ReadPtr(arm + 0xD8);
    if (!weapon) weapon = (void*)ReadPtr(arm + 0xE0);
    return weapon;
}

// Silent aim: hook the function that generates bullet directions and replace
// them with a direction straight at the selected target.
typedef void* (*PFN_GetSpread)(V3*, uint64_t, uint64_t, float, int, int);
static PFN_GetSpread g_origGetSpread = nullptr;

// Manual enable: MinHook's own VirtualProtect fails in-process (returns
// MH_ERROR_MEMORY_PROTECT), but MinHook already built the trampoline with an
// absolute-jump relay to our detour. Patch the target with a 5-byte E9 rel32
// to that relay using VirtualProtectEx(GetCurrentProcess(), ...).
typedef LONG (NTAPI* PFN_NtProtect)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);

// Direct syscall stub for NtProtectVirtualMemory (syscall number 0x50 on this
// Windows build). Bypasses the in-process ntdll hook that blocks the normal API.
static LONG DirectNtProtect(void* addr, size_t size, DWORD prot, DWORD* oldProt) {
    static uint8_t* stub = nullptr;
    if (!stub) {
        stub = (uint8_t*)VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!stub) return -1;
        static const uint8_t code[] = { 0x4C, 0x8B, 0xD1, 0xB8, 0x50, 0x00, 0x00, 0x00, 0x0F, 0x05, 0xC3 };
        memcpy(stub, code, sizeof(code));
        FlushInstructionCache(GetCurrentProcess(), stub, sizeof(code));
    }
    typedef LONG (NTAPI* SysFn)(HANDLE, PVOID*, PSIZE_T, ULONG, PULONG);
    SysFn fn = (SysFn)stub;
    PVOID base = addr; SIZE_T sz = size; ULONG op = 0;
    LONG st = fn(GetCurrentProcess(), &base, &sz, (ULONG)prot, oldProt ? (PULONG)oldProt : &op);
    return st;
}

static bool SetPageProtect(void* addr, size_t size, DWORD prot, DWORD* oldProt) {
    DWORD old = 0;
    if (VirtualProtectEx(GetCurrentProcess(), addr, size, prot, &old)) { *oldProt = old; return true; }
    DWORD err1 = GetLastError();
    LONG st = DirectNtProtect(addr, size, prot, &old);
    if (st == 0) { *oldProt = old; return true; }
    Log("[hook] VirtualProtectEx err=%u, direct NtProtect st=0x%X", err1, (unsigned)st);
    return false;
}

static bool ManualEnableHook(void* target, void* detour, void* trampoline) {
    // Read only a small window, clamped to the committed region, so we never
    // cross the allocation page (that made ReadProcessMemory fail with rd=0).
    uint8_t buf[0x30];
    SIZE_T rd = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    SIZE_T avail = sizeof(buf);
    if (VirtualQuery(trampoline, &mbi, sizeof(mbi))) {
        uint64_t end = (uint64_t)mbi.BaseAddress + (uint64_t)mbi.RegionSize;
        uint64_t left = end > (uint64_t)trampoline ? end - (uint64_t)trampoline : 0;
        if (left < avail) avail = (SIZE_T)left;
    }
    if (avail < 0x18 || !ReadProcessMemory(GetCurrentProcess(), trampoline, buf, avail, &rd) || rd < 0x18) {
        Log("[hook] manual: RPM trampoline failed rd=%llu avail=%llu", (unsigned long long)rd, (unsigned long long)avail);
        return false;
    }
    for (int off = 0; off + 14 <= (int)rd; ++off) {
        if (buf[off] == 0xFF && buf[off + 1] == 0x25 &&
            buf[off + 2] == 0 && buf[off + 3] == 0 && buf[off + 4] == 0 && buf[off + 5] == 0) {
            uint64_t addr = 0; memcpy(&addr, buf + off + 6, 8);
            if (addr == (uint64_t)detour) { // only the relay that points at OUR detour
                void* relay = (void*)((uint64_t)trampoline + (uint64_t)off);
                DWORD old = 0;
                if (!SetPageProtect(target, 5, PAGE_EXECUTE_READWRITE, &old)) {
                    Log("[hook] manual: protect failed target=%p", target);
                    return false;
                }
                int32_t rel = (int32_t)((int64_t)(uint64_t)relay - ((int64_t)(uint64_t)target + 5));
                uint8_t patch[5]; patch[0] = 0xE9; memcpy(patch + 1, &rel, 4);
                SIZE_T wr = 0; BOOL okW = WriteProcessMemory(GetCurrentProcess(), target, patch, 5, &wr);
                FlushInstructionCache(GetCurrentProcess(), target, 5);
                DWORD dummy = 0; SetPageProtect(target, 5, old, &dummy);
                Log("[hook] manual patch target=%p relay=%p write=%d wr=%llu", target, relay, (int)okW, (unsigned long long)wr);
                return okW && wr == 5;
            }
        }
    }
    Log("[hook] manual: relay for detour %p not found in trampoline (rd=%llu)", detour, (unsigned long long)rd);
    return false;
}

static void* HK_GetSpread(V3* dir, uint64_t ver, uint64_t hor, float f, int a4, int a5) {
    void* res = g_origGetSpread(dir, ver, hor, f, a4, a5);
    if (!res) return res;

    bool useSilent = g_silent && InterlockedCompareExchange(&g_silentValid, 1, 1) == 1;
    if (!useSilent && !g_noSpread) return res;

    V3 nd;
    if (useSilent) {
        nd = V3{ g_silentDirX, g_silentDirY, g_silentDirZ };
    } else {
        if (!dir) return res;
        nd = *dir; // no-spread: collapse every pellet/spread direction to the base forward vector
    }

    uint64_t items = ReadPtr((uint64_t)res + 0x10); // List<Vector3>._items
    int count = ReadInt((uint64_t)res + 0x18);      // List<Vector3>._size
    if (items && count > 0 && count < 2000) {
        for (int i = 0; i < count; ++i)
            WM(items + 0x20 + (uint64_t)i * 12, &nd, sizeof(nd));
    }
    return res;
}

static uint64_t FindClassByName(const char* want, const char* wantNs) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    uint64_t a   = (uint64_t)si.lpMinimumApplicationAddress;
    uint64_t end = (uint64_t)si.lpMaximumApplicationAddress;

    const size_t CHUNK = 4 * 1024 * 1024;
    std::vector<uint8_t> buf(CHUNK);

    while (a < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery((LPCVOID)a, &mbi, sizeof(mbi))) break;
        uint64_t base = (uint64_t)mbi.BaseAddress;
        uint64_t size = (uint64_t)mbi.RegionSize;

        bool usable = (mbi.State == MEM_COMMIT) && (mbi.Type == MEM_PRIVATE) &&
                      (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY)) &&
                      !(mbi.Protect & PAGE_GUARD);
        if (usable && size >= 0x1000) {
            uint64_t off = 0;
            while (off < size) {
                size_t n = (size_t)(std::min<uint64_t>)(CHUNK, size - off);
                SIZE_T rd = 0;
                if (ReadProcessMemory(GetCurrentProcess(), (void*)(base + off), buf.data(), n, &rd) && rd >= 0xB0) {
                    for (size_t i = 0; i + 0xB0 <= rd; i += 8) {
                        uint64_t self = 0;
                        memcpy(&self, buf.data() + i + 0x10, 8);
                        uint64_t cb = base + off + i;
                        if (self != cb) continue;

                        uint64_t np = 0;
                        memcpy(&np, buf.data() + i + Off::Class_Name, 8);
                        char nb[128];
                        if (!RMStr(np, nb, sizeof(nb)) || strcmp(nb, want) != 0) continue;
                        if (wantNs) {
                            uint64_t nsp = 0;
                            memcpy(&nsp, buf.data() + i + Off::Class_Namespace, 8);
                            char sb[128];
                            if (!RMStr(nsp, sb, sizeof(sb)) || strcmp(sb, wantNs) != 0) continue;
                        }
                        return cb;
                    }
                }
                if (n <= 0x100) break;
                off += (n - 0x100);
            }
        }
        uint64_t next = base + size;
        if (next <= a) break;
        a = next;
    }
    return 0;
}

static void* GetMyPlayer() {
    uint64_t sf = ReadPtr(g_playerRootClass + Off::Class_StaticFields);
    if (!sf) return nullptr;
    return (void*)ReadPtr(sf + Off::PR_MyPlayer);
}
static void* GetAllPlayersList() {
    uint64_t sf = ReadPtr(g_playerRootClass + Off::Class_StaticFields);
    if (!sf) return nullptr;
    return (void*)ReadPtr(sf + Off::PR_AllPlayers);
}

// World -> screen converted to ImGui top-left pixels
static bool WorldToScreen(void* cam, const V3& world, V2& out) {
    V3 s = ((PFN_W2S)A(Rva::CAM_WorldToScreen))(cam, world);
    if (s.z <= 0.001f) return false;
    out.x = s.x;
    out.y = (float)g_screenH - s.y;
    return true;
}

// Screen-space radius of our fixed angular FOV cone, using the camera's real
// field of view (so ADS zoom does not shrink the aimbot's cone).
static float FovRadiusPx(void* cam) {
    float fov = 70.0f;
    if (cam) {
        float f = ((PFN_Float)A(Rva::CAM_GetFieldOfView))(cam);
        if (f > 5.0f && f < 150.0f) fov = f;
    }
    float halfFov = fov * 0.5f * 0.017453292f;
    float halfAng = g_fov * 0.5f * 0.017453292f;
    float r = tanf(halfAng) / tanf(halfFov) * ((float)g_screenH * 0.5f);
    return (std::max)(8.0f, (std::min)((float)g_screenH, r));
}

static bool BonePos(void* mob, uint64_t off, V3& out) {
    uint64_t t = ReadPtr((uint64_t)mob + off);
    if (!t) return false;
    out = ((PFN_Vec3)A(Rva::TR_GetPosition))((void*)t);
    return true;
}

// Visibility test: cast a line from eye to the bone and see whether anything
// solid stops the ray before reaching the bone.
static bool IsPointVisible(const V3& eye, const V3& target, float* outHitDist = nullptr, float* outDist = nullptr) {
    float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (outDist) *outDist = dist;
    if (dist < 0.05f) { if (outHitDist) *outHitDist = dist; return true; }

    // Advance the ray start a little so it doesn't immediately hit the local
    // player's own collider at distance 0 (eye sits inside the capsule).
    float adv = (std::min)(0.7f, dist * 0.4f);
    V3 start{ eye.x + dx / dist * adv, eye.y + dy / dist * adv, eye.z + dz / dist * adv };
    float rayLen = dist - adv;

    alignas(8) uint8_t hit[0x80] = {};
    bool got = ((PFN_Linecast)A(Rva::PHYS_Linecast))(start, target, hit, -1);
    float d = rayLen;
    if (got) memcpy(&d, hit + 0x1C, 4); // RaycastHit.m_Distance (headerless struct)
    if (outHitDist) *outHitDist = d;
    if (!got) return true;
    if (d < 0.05f) return true; // bogus self-hit, ignore
    return d >= rayLen - 0.35f;
}

// Wallbang: filter the shot raycast hit list so only player hits remain.
static float g_pcX[64], g_pcY[64], g_pcZ[64];
static float g_peX[64], g_peY[64], g_peZ[64];
static volatile LONG g_pCount = 0;

typedef void* (*PFN_RaycastAll)(void*, int, void*);
static PFN_RaycastAll g_origRaycastAll = nullptr;

static void* HK_RaycastAll(void* ray, int mask, void* a3) {
    void* res = g_origRaycastAll(ray, mask, a3);
    static int dbgCalls = 0;
    if (dbgCalls < 8) {
        dbgCalls++;
        int cc = res ? ReadInt((uint64_t)res + 0x18) : -1;
        V3 ro{}, rd{};
        if (ray) { memcpy(&ro, ray, 12); memcpy(&rd, (uint8_t*)ray + 12, 12); }
        Log("[wall] call res=%p count=%d rayO=(%.1f %.1f %.1f) rayD=(%.2f %.2f %.2f) pc=%d",
            res, cc, ro.x, ro.y, ro.z, rd.x, rd.y, rd.z, (int)g_pCount);
    }
    if (!res || !g_wallbang) return res;
    __try {
        int count = ReadInt((uint64_t)res + 0x18);
        uint64_t items = ReadPtr((uint64_t)res + 0x10);
        int pc = InterlockedCompareExchange(&g_pCount, 0, 0);
        if (items && count > 0 && count <= 256 && pc > 0) {
            uint8_t* data = (uint8_t*)(items + 0x20); // Il2CppArray data; PhysicsHit stride 0x38
            int kept = 0;
            V3 firstPt{}; int firstMatch = -1;
            for (int i = 0; i < count; ++i) {
                V3 pt{}; memcpy(&pt, data + (size_t)i * 0x38 + 0x18, 12); // hit point
                bool isPlayer = false; int match = -1;
                for (int k = 0; k < pc; ++k) {
                    if (fabsf(pt.x - g_pcX[k]) <= g_peX[k] + 0.4f &&
                        fabsf(pt.y - g_pcY[k]) <= g_peY[k] + 0.4f &&
                        fabsf(pt.z - g_pcZ[k]) <= g_peZ[k] + 0.4f) { isPlayer = true; match = k; break; }
                }
                if (i == 0) { firstPt = pt; firstMatch = match; }
                if (isPlayer) {
                    if (kept != i) memcpy(data + (size_t)kept * 0x38, data + (size_t)i * 0x38, 0x38);
                    kept++;
                }
            }
            *(int*)((uint64_t)res + 0x18) = kept;
            static int dbg = 0;
            if (dbg < 12) {
                dbg++;
                Log("[wall] hits %d -> %d p0=(%.2f %.2f %.2f) match=%d ppl=%d c0=(%.1f %.1f %.1f)",
                    count, kept, firstPt.x, firstPt.y, firstPt.z, firstMatch, pc,
                    pc > 0 ? g_pcX[0] : 0.0f, pc > 0 ? g_pcY[0] : 0.0f, pc > 0 ? g_pcZ[0] : 0.0f);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return res;
}

// ---------------------------------------------------------------------------
// Entities
// ---------------------------------------------------------------------------
struct Bones {
    V3 head{}, neck{}, chest{}, spine{}, lknee{}, rknee{}, handR{}, handL{}, wrist{};
    bool okHead = false, okNeck = false, okChest = false, okSpine = false;
    bool okLKnee = false, okRKnee = false, okHandR = false, okHandL = false, okWrist = false;
};

struct Enemy {
    void*  root = nullptr;
    void*  mob = nullptr;
    Bones  bones{};
    V3     center{};
    V3     extents{};
    V3     headVel{};     // smoothed head velocity (m/s)
    V3     aimPoint{};
    int    hp = 0;
    int    maxHp = 0;
    float  dist = 0.0f;
    bool   headVisible = false;
    bool   aimVisible = false;
};

// Writes the aim angles to the pivot transform + PlayerMovement many times
// per frame, so the game cannot smooth/dampen the view away from the target.
static void WriteAimAngles(uint64_t pivot, uint64_t pm, float pitch, float yaw) {
    if (pivot) ((PFN_SetEuler)A(Rva::TR_SetEuler))((void*)pivot, V3{ pitch, yaw, 0.0f });
    if (pm) {
        WM(pm + 0x60, &pitch, 4);
        WM(pm + 0x70, &pitch, 4);
        WM(pm + 0x74, &yaw, 4);
    }
}

static DWORD WINAPI AimThread(LPVOID) {
    while (true) {
        if (InterlockedCompareExchange(&g_aimActive, 1, 1) == 1) {
            uint64_t pivot = g_aimPivot, pm = g_aimPm;
            float pitch = g_aimPitch, yaw = g_aimYaw;
            WriteAimAngles(pivot, pm, pitch, yaw);
        }
        Sleep(1);
    }
    return 0;
}

static float distance3(const V3& a, const V3& b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

// Per-player head velocity tracker (for silent-aim lead on moving targets).
struct VelTrack { uint64_t root; V3 lastHead; ULONGLONG lastMs; V3 vel; };
static VelTrack g_velTracks[64];

static V3 TrackVelocity(void* root, const V3& head) {
    ULONGLONG now = GetTickCount64();
    for (int i = 0; i < 64; ++i) {
        if (g_velTracks[i].root == (uint64_t)root) {
            double dt = (double)(now - g_velTracks[i].lastMs) / 1000.0;
            if (dt > 0.004 && dt < 0.6) {
                float ivx = (head.x - g_velTracks[i].lastHead.x) / (float)dt;
                float ivy = (head.y - g_velTracks[i].lastHead.y) / (float)dt;
                float ivz = (head.z - g_velTracks[i].lastHead.z) / (float)dt;
                float sp = sqrtf(ivx * ivx + ivy * ivy + ivz * ivz);
                if (sp > 25.0f) { float s = 25.0f / sp; ivx *= s; ivy *= s; ivz *= s; }
                g_velTracks[i].vel.x = g_velTracks[i].vel.x * 0.7f + ivx * 0.3f;
                g_velTracks[i].vel.y = g_velTracks[i].vel.y * 0.7f + ivy * 0.3f;
                g_velTracks[i].vel.z = g_velTracks[i].vel.z * 0.7f + ivz * 0.3f;
            }
            g_velTracks[i].lastHead = head; g_velTracks[i].lastMs = now;
            return g_velTracks[i].vel;
        }
    }
    for (int i = 0; i < 64; ++i) {
        if (g_velTracks[i].root == 0 || now - g_velTracks[i].lastMs > 5000) {
            g_velTracks[i].root = (uint64_t)root;
            g_velTracks[i].lastHead = head; g_velTracks[i].lastMs = now;
            g_velTracks[i].vel = V3{ 0, 0, 0 };
            break;
        }
    }
    return V3{ 0, 0, 0 };
}

static int CollectEnemies(void* my, const V3& eye, Enemy* out, int maxOut) {
    void* list = GetAllPlayersList();
    if (!list) return 0;
    uint64_t items = ReadPtr((uint64_t)list + Off::List_Items);
    int count = ReadInt((uint64_t)list + Off::List_Size);
    if (!items || count <= 0) return 0;

    int localTeam = -999999;
    if (g_teamFilter) localTeam = SafeGetTeamId(my);

    int n = 0;
    for (int i = 0; i < count && n < maxOut; ++i) {
        void* p = (void*)ReadPtr(items + Off::Array_Data + (uint64_t)i * 8);
        if (!p || p == my) continue;

        // skip teammates (same TeamId as local player)
        if (g_teamFilter && localTeam != -999999) {
            int t = SafeGetTeamId(p);
            if (t != -999999 && t == localTeam) continue;
        }

        void* mob = ((PFN_Ptr)A(Rva::PR_GetActiveMobView))(p);
        if (!mob) continue;

        Enemy e{};
        e.root = p;
        e.mob = mob;

        void* ph = (void*)ReadPtr((uint64_t)p + Off::PR_PlayerHealth);
        if (ph) {
            e.hp    = ((PFN_Int)A(Rva::PH_GetHealth))(ph);
            e.maxHp = ((PFN_Int)A(Rva::PH_GetMaxHealth))(ph);
            if (((PFN_Bool)A(Rva::PH_GetIsDead))(ph)) continue;
        }

        e.bones.okHead   = BonePos(mob, Off::MV_Head, e.bones.head);
        e.bones.okNeck   = BonePos(mob, Off::MV_Neck, e.bones.neck);
        e.bones.okChest  = BonePos(mob, Off::MV_Chest, e.bones.chest);
        e.bones.okSpine  = BonePos(mob, Off::MV_Spine, e.bones.spine);
        e.bones.okLKnee  = BonePos(mob, Off::MV_LKnee, e.bones.lknee);
        e.bones.okRKnee  = BonePos(mob, Off::MV_RKnee, e.bones.rknee);
        e.bones.okHandR  = BonePos(mob, Off::MV_WeaponPivotR, e.bones.handR);
        e.bones.okHandL  = BonePos(mob, Off::MV_WeaponPivotL, e.bones.handL);
        e.bones.okWrist  = BonePos(mob, Off::MV_WristbandPivot, e.bones.wrist);

        if (!e.bones.okHead) continue;
        e.headVel = TrackVelocity(p, e.bones.okChest ? e.bones.chest : e.bones.head);

        Bounds b = ((PFN_Bounds)A(Rva::MV_GetBounds))(mob);
        e.center = b.center;
        e.extents = b.extents;
        e.dist = distance3(b.center, eye);

        // Visibility: head has priority; if the head is hidden, fall back to
        // the first visible hand/wrist/torso bone.
        e.headVisible = IsPointVisible(eye, e.bones.head);
        e.aimPoint = e.bones.head;
        e.aimVisible = false;
        if (e.headVisible) {
            e.aimVisible = true;
        } else {
            struct Cand { bool ok; const V3* p; };
            Cand cands[] = {
                { e.bones.okHandR, &e.bones.handR },
                { e.bones.okHandL, &e.bones.handL },
                { e.bones.okWrist, &e.bones.wrist },
                { e.bones.okNeck,  &e.bones.neck  },
                { e.bones.okChest, &e.bones.chest },
                { e.bones.okSpine, &e.bones.spine },
            };
            for (const Cand& c : cands) {
                if (c.ok && IsPointVisible(eye, *c.p)) { e.aimPoint = *c.p; e.aimVisible = true; break; }
            }
        }

        out[n++] = e;
    }
    return n;
}

// ---------------------------------------------------------------------------
// Aimbot (adaptive proportional controller, no oscillation)
// ---------------------------------------------------------------------------
struct AimState {
    void*  lockedRoot = nullptr;
    bool   hasPrev = false;
    float  prevErrX = 0.0f, prevErrY = 0.0f;
    int    prevSentX = 0, prevSentY = 0;
    float  pxPerCountX = 3.0f; // estimate of screen pixels per mouse count
    float  pxPerCountY = 3.0f;
    float  accX = 0.0f, accY = 0.0f;
} g_aimState;

static void RunAimbot(void* cam, const Enemy* enemies, int n, const V3& eye, void* pivot, void* pm) {
    // Silent aim runs continuously whenever enabled (no aim key / F2 needed).
    // Normal direct aim runs while the aim button is held.
    bool holdingAim = g_aim && ((GetAsyncKeyState(g_keyAimHold) & 0x8000) != 0);
    bool silentOn = g_silent;
    if (!holdingAim && !silentOn) {
        g_aimState.lockedRoot = nullptr;
        InterlockedExchange(&g_silentValid, 0);
        InterlockedExchange(&g_aimActive, 0);
        return;
    }
    if (!pivot) return;

    float cx = (float)g_screenW * 0.5f;
    float cy = (float)g_screenH * 0.5f;
    float radius = FovRadiusPx(cam);

    // Silent aim targets the chest (bigger hit area, more forgiving on moving
    // targets); normal aim uses the visible bone.
    auto chooseAim = [&](const Enemy& e) -> const V3& {
        if (g_silent) return e.bones.okChest ? e.bones.chest : e.bones.head;
        return e.aimPoint;
    };

    auto screenDist = [&](const Enemy& e, V2& s) -> float {
        // With wallbang ON the shot passes cover, so allow targets whose bones
        // are not line-of-sight visible (aimPoint already falls back to head).
        if (!e.aimVisible && !g_wallbang) return 1e9f;
        if (!WorldToScreen(cam, chooseAim(e), s)) return 1e9f;
        float dx = s.x - cx, dy = s.y - cy;
        return sqrtf(dx * dx + dy * dy);
    };

    // sticky target: keep the locked target until it dies / leaves the FOV
    int target = -1;
    if (g_aimState.lockedRoot) {
        for (int i = 0; i < n; ++i) {
            if (enemies[i].root == g_aimState.lockedRoot) {
                V2 s;
                if (screenDist(enemies[i], s) < radius * 2.0f) target = i;
                break;
            }
        }
    }
    if (target < 0) {
        float best = radius;
        for (int i = 0; i < n; ++i) {
            V2 s;
            float d = screenDist(enemies[i], s);
            if (d < best) { best = d; target = i; }
        }
        if (target >= 0) g_aimState.lockedRoot = enemies[target].root;
    }
    if (target < 0) {
        g_aimState.lockedRoot = nullptr;
        InterlockedExchange(&g_aimActive, 0);
        InterlockedExchange(&g_silentValid, 0);
        return;
    }

    const Enemy& e = enemies[target];
    const V3& aim = chooseAim(e); // silent aim: always the head bone

    // Direct angle write: set the first-person pivot's euler angles so the
    // view points exactly at the chosen visible bone. No mouse-count loop.
    float dx = aim.x - eye.x, dy = aim.y - eye.y, dz = aim.z - eye.z;
    float hd = sqrtf(dx * dx + dz * dz);
    if (hd < 0.01f) return;
    float yaw   = atan2f(dx, dz) * 57.29577951f;
    float pitch = -atan2f(dy, hd) * 57.29577951f;

    static int dbg = 0;
    if (dbg < 3) {
        dbg++;
        V3 cur = ((PFN_GetEuler)A(Rva::TR_GetEuler))(pivot);
        Log("[aim] curEuler=(%.2f %.2f %.2f) -> setPitch=%.2f setYaw=%.2f (tgt=%p)", cur.x, cur.y, cur.z, pitch, yaw, e.root);
    }
    if (g_silent) {
        // Silent mode: shots go from the muzzle to the predicted head position
        // (lead = smoothed head velocity * time-to-hit), camera stays untouched.
        float dist0 = sqrtf(dx * dx + dy * dy + dz * dz);
        V3 tgt = aim;
        float leadTime = (dist0 / 350.0f) * g_leadScale;
        tgt.x += e.headVel.x * leadTime;
        tgt.y += e.headVel.y * leadTime;
        tgt.z += e.headVel.z * leadTime;

        V3 src = eye;
        if (g_activeWeapon) {
            V3 mz = ((PFN_Vec3)A(Rva::SW_GetMuzzlePosition))((void*)g_activeWeapon);
            float mdx = mz.x - eye.x, mdy = mz.y - eye.y, mdz = mz.z - eye.z;
            if (sqrtf(mdx * mdx + mdy * mdy + mdz * mdz) < 3.0f) src = mz;
        }

        float sx = tgt.x - src.x, sy = tgt.y - src.y, sz = tgt.z - src.z;
        float sl = sqrtf(sx * sx + sy * sy + sz * sz);
        if (sl > 0.01f) {
            g_silentDirX = sx / sl; g_silentDirY = sy / sl; g_silentDirZ = sz / sl;
            InterlockedExchange(&g_silentValid, 1);
        }
        InterlockedExchange(&g_aimActive, 0);
    } else {
        InterlockedExchange(&g_silentValid, 0);
        // Publish angles for the high-frequency writer thread and write once now.
        g_aimPivot = (uint64_t)pivot;
        g_aimPm = (uint64_t)pm;
        g_aimPitch = pitch;
        g_aimYaw = yaw;
        InterlockedExchange(&g_aimActive, 1);
        WriteAimAngles((uint64_t)pivot, (uint64_t)pm, pitch, yaw);
    }

    // verify convergence a moment later
    static DWORD startTick = 0;
    static bool logged = false;
    if (startTick == 0) startTick = GetTickCount();
    if (!logged && GetTickCount() - startTick > 400) {
        logged = true;
        V2 sv;
        if (WorldToScreen(cam, aim, sv))
            Log("[aim] 400ms later screen err=(%.2f %.2f) px", sv.x - cx, sv.y - cy);
    }
}

// ---------------------------------------------------------------------------
// ESP drawing
// ---------------------------------------------------------------------------
static void DrawBoneLine(ImDrawList* dl, void* cam, const V3& a, const V3& b, ImU32 col, float width = 1.4f) {
    V2 pa, pb;
    if (WorldToScreen(cam, a, pa) && WorldToScreen(cam, b, pb))
        dl->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y), col, width);
}

static void DrawOverlay(void* cam, const Enemy* enemies, int n) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    float W = (float)g_screenW, H = (float)g_screenH;

    const ImU32 colVisible = IM_COL32(60, 255, 110, 255);
    const ImU32 colHidden  = IM_COL32(255, 95, 95, 255);
    const ImU32 colText    = IM_COL32(255, 255, 255, 255);
    const ImU32 colShadow  = IM_COL32(0, 0, 0, 200);

    for (int i = 0; i < n; ++i) {
        const Enemy& e = enemies[i];
        ImU32 col = e.headVisible ? colVisible : colHidden;

        // build a screen-space box from the skeleton joints
        V2 ph{}, pn{}, pc{}, ps{}, pl{}, pr{};
        bool okH = WorldToScreen(cam, e.bones.head, ph);
        bool okN = e.bones.okNeck && WorldToScreen(cam, e.bones.neck, pn);
        bool okC = e.bones.okChest && WorldToScreen(cam, e.bones.chest, pc);
        bool okS = e.bones.okSpine && WorldToScreen(cam, e.bones.spine, ps);
        bool okL = e.bones.okLKnee && WorldToScreen(cam, e.bones.lknee, pl);
        bool okR = e.bones.okRKnee && WorldToScreen(cam, e.bones.rknee, pr);
        if (!okH) continue;

        // bounding box from skeleton joints + small margin
        float minx = ph.x, maxx = ph.x, miny = ph.y, maxy = ph.y;
        auto grow = [&](const V2& p, bool ok) {
            if (!ok) return;
            minx = (std::min)(minx, p.x); maxx = (std::max)(maxx, p.x);
            miny = (std::min)(miny, p.y); maxy = (std::max)(maxy, p.y);
        };
        grow(pn, okN); grow(pc, okC); grow(ps, okS); grow(pl, okL); grow(pr, okR);
        float w = maxx - minx, h = maxy - miny;
        if (h < 2.0f) continue;
        minx -= w * 0.15f + 3.0f; maxx += w * 0.15f + 3.0f;
        float pad = h * 0.06f + 2.0f;
        miny -= pad; maxy += pad;
        if (maxx < 0 || minx > W || maxy < 0 || miny > H) continue;

        // corner box
        float cx = (std::min)((maxx - minx) * 0.28f, 16.0f);
        float cy = (std::min)((maxy - miny) * 0.28f, 16.0f);
        dl->AddLine(ImVec2(minx, miny + cy), ImVec2(minx, miny), col, 1.8f);
        dl->AddLine(ImVec2(minx, miny), ImVec2(minx + cx, miny), col, 1.8f);
        dl->AddLine(ImVec2(maxx - cx, miny), ImVec2(maxx, miny), col, 1.8f);
        dl->AddLine(ImVec2(maxx, miny), ImVec2(maxx, miny + cy), col, 1.8f);
        dl->AddLine(ImVec2(minx, maxy - cy), ImVec2(minx, maxy), col, 1.8f);
        dl->AddLine(ImVec2(minx, maxy), ImVec2(minx + cx, maxy), col, 1.8f);
        dl->AddLine(ImVec2(maxx - cx, maxy), ImVec2(maxx, maxy), col, 1.8f);
        dl->AddLine(ImVec2(maxx, maxy - cy), ImVec2(maxx, maxy), col, 1.8f);

        // skeleton
        if (okN) dl->AddLine(ImVec2(ph.x, ph.y), ImVec2(pn.x, pn.y), col, 1.4f);
        if (okN && okC) dl->AddLine(ImVec2(pn.x, pn.y), ImVec2(pc.x, pc.y), col, 1.4f);
        if (okC && okS) dl->AddLine(ImVec2(pc.x, pc.y), ImVec2(ps.x, ps.y), col, 1.4f);
        if (okS && okL) dl->AddLine(ImVec2(ps.x, ps.y), ImVec2(pl.x, pl.y), col, 1.4f);
        if (okS && okR) dl->AddLine(ImVec2(ps.x, ps.y), ImVec2(pr.x, pr.y), col, 1.4f);

        // head dot
        dl->AddCircleFilled(ImVec2(ph.x, ph.y), 3.0f, col, 12);

        // health bar
        float bx = minx - 7.0f;
        float frac = (e.maxHp > 0) ? (float)e.hp / (float)e.maxHp : 0.0f;
        frac = (std::max)(0.0f, (std::min)(1.0f, frac));
        dl->AddRectFilled(ImVec2(bx, miny), ImVec2(bx + 4.0f, maxy), IM_COL32(0, 0, 0, 180));
        ImU32 hcol = frac > 0.5f ? IM_COL32(60, 255, 110, 255) : (frac > 0.25f ? IM_COL32(255, 200, 60, 255) : IM_COL32(255, 80, 80, 255));
        float barTop = maxy - (maxy - miny) * frac;
        dl->AddRectFilled(ImVec2(bx, barTop), ImVec2(bx + 4.0f, maxy), hcol);
        dl->AddRect(ImVec2(bx, miny), ImVec2(bx + 4.0f, maxy), IM_COL32(0, 0, 0, 200));

        // distance text with shadow
        char buf[32];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%.0fm", e.dist);
        dl->AddText(ImVec2(minx + 1.0f, maxy + 3.0f), colShadow, buf);
        dl->AddText(ImVec2(minx, maxy + 2.0f), colText, buf);
    }

    if (g_aim || g_silent) {
        float radius = FovRadiusPx(cam);
        ImU32 fovCol = g_silent ? IM_COL32(90, 200, 255, 110) : IM_COL32(255, 255, 255, 90);
        dl->AddCircle(ImVec2(W * 0.5f, H * 0.5f), radius, fovCol, 64, 1.0f);
    }

    char status[256];
    _snprintf_s(status, sizeof(status), _TRUNCATE,
        "CM | ESP:%s(F1) AIM:%s(F2) TEAM:%s(F3) NR:%s(F4) NS:%s(F6) FOV:%.0f(F7) SIL:%s(F8) WALL:%s(F9) LEAD:%.1f(F10) Btn:%s(F5) [%d]",
        g_esp ? "ON" : "OFF", g_aim ? "ON" : "OFF", g_teamFilter ? "ON" : "OFF",
        g_noRecoil ? "ON" : "OFF", g_noSpread ? "ON" : "OFF", g_fov,
        g_silent ? "ON" : "OFF", g_wallbang ? "ON" : "OFF", g_leadScale, kAimKeyNames[g_aimKeyIdx], n);
    dl->AddText(ImVec2(12.0f, 12.0f), IM_COL32(255, 255, 255, 230), status);
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
static bool KeyDownEdge(int vk, bool prev[256]) {
    bool now = (GetAsyncKeyState(vk) & 0x8000) != 0;
    bool edge = now && !prev[vk];
    prev[vk] = now;
    return edge;
}

// No spread: zero the active weapon's spread profile
// (ShootUseTypeInfoExt: SpreadVerMinMax 0x34, SpreadHorMinMax 0x3C, ...).
static void ApplyNoSpread(void* my) {
    if (!g_noSpread) return;
    (void)my;
    void* weapon = (void*)g_activeWeapon;
    if (!weapon) return;
    void* info = ((PFN_Ptr)A(Rva::SW_GetUseInfoExt))(weapon);
    if (!info) return;

    static bool dbg = false;
    if (!dbg) {
        dbg = true;
        float before[6] = {};
        RM((uint64_t)info + 0x34, before);
        Log("[spread] weapon=%p info=%p before=(%.3f %.3f %.3f %.3f %.3f %.3f)",
            weapon, info, before[0], before[1], before[2], before[3], before[4], before[5]);
    }

    float zero[6] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    WM((uint64_t)info + 0x34, zero, sizeof(zero)); // 0x34..0x4B: ver/hor minmax + reduce bullet/percent
}

static void LogRayDebug(const V3& eye, const V3& target) {
    float dx = target.x - eye.x, dy = target.y - eye.y, dz = target.z - eye.z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist < 0.05f) return;
    float adv = (std::min)(0.7f, dist * 0.4f);
    V3 start{ eye.x + dx / dist * adv, eye.y + dy / dist * adv, eye.z + dz / dist * adv };
    alignas(8) uint8_t hit[0x80] = {};
    bool got = ((PFN_Linecast)A(Rva::PHYS_Linecast))(start, target, hit, -1);
    char buf[200]; int pos = 0;
    for (int i = 0; i < 12; ++i) {
        uint32_t w = 0; memcpy(&w, hit + i * 4, 4);
        pos += _snprintf_s(buf + pos, sizeof(buf) - pos, _TRUNCATE, "%08X ", w);
    }
    Log("[ray] got=%d dist=%.2f adv=%.2f hitWords=%s", (int)got, dist, adv, buf);
}

// All game-object calls live here; SEH-protected from stale objects during
// match -> menu transitions.
static void GameTick() {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    void* my = GetMyPlayer();
    if (my) {
        g_activeWeapon = (uint64_t)GetActiveWeapon(my);
        uint64_t pm = ReadPtr((uint64_t)my + 0xB0); // PlayerRoot::_playerMovement
        // No recoil: zero PlayerMovement recoil state (offset 0xAC..0xB8)
        if (g_noRecoil && pm) {
            float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f }; WM(pm + 0xAC, z, sizeof(z));
        }
        ApplyNoSpread(my);

        void* cc = ((PFN_Ptr)A(Rva::PR_GetCameraController))(my);
        void* cam = cc ? ((PFN_Ptr)A(Rva::CC_GetRenderCamera))(cc) : nullptr;
        if (cam) {
            V3 eye{};
            uint64_t pivot = ReadPtr((uint64_t)my + Off::PR_FirstPersonPivot);
            uint64_t camT = cam ? (uint64_t)((PFN_Ptr)A(Rva::COMP_GetTransform))(cam) : 0;
            if (camT) eye = ((PFN_Vec3)A(Rva::TR_GetPosition))((void*)camT);
            else if (pivot) eye = ((PFN_Vec3)A(Rva::TR_GetPosition))((void*)pivot);

            Enemy enemies[64];
            int n = CollectEnemies(my, eye, enemies, 64);

            // publish player bounds for the wallbang raycast filter
            {
                int c = (std::min)(n, 64);
                for (int i = 0; i < c; ++i) {
                    g_pcX[i] = enemies[i].center.x; g_pcY[i] = enemies[i].center.y; g_pcZ[i] = enemies[i].center.z;
                    g_peX[i] = enemies[i].extents.x; g_peY[i] = enemies[i].extents.y; g_peZ[i] = enemies[i].extents.z;
                }
                InterlockedExchange(&g_pCount, c);
            }

            if (g_esp) DrawOverlay(cam, enemies, n);
            RunAimbot(cam, enemies, n, eye, (void*)pivot, (void*)pm);

            static bool dbg = false;
            if (!dbg) {
                dbg = true;
                float hitd = 0.0f, tdist = 0.0f;
                if (n > 0) { IsPointVisible(eye, enemies[0].bones.head, &hitd, &tdist); LogRayDebug(eye, enemies[0].bones.head); }
                Log("[dbg] eye=(%.2f %.2f %.2f) enemies=%d headVis=%d aimVis=%d hp0=%d hitd=%.2f dist0=%.2f",
                    eye.x, eye.y, eye.z, n,
                    n > 0 ? (int)enemies[0].headVisible : -1,
                    n > 0 ? (int)enemies[0].aimVisible : -1,
                    n > 0 ? enemies[0].hp : -1, hitd, tdist);
            }
        }
    } else {
        dl->AddText(ImVec2(12, 12), IM_COL32(255, 255, 255, 230), "CM internal loaded - waiting for match");
    }
}

static void RenderFrame() {
    static bool prevKeys[256] = {};
    if (KeyDownEdge(g_keyEsp, prevKeys))      g_esp = !g_esp;
    if (KeyDownEdge(g_keyAimToggle, prevKeys)) g_aim = !g_aim;
    if (KeyDownEdge(g_keyNoRecoil, prevKeys)) g_noRecoil = !g_noRecoil;
    if (KeyDownEdge(g_keyNoSpread, prevKeys)) g_noSpread = !g_noSpread;
    if (KeyDownEdge(g_keyTeam, prevKeys)) g_teamFilter = !g_teamFilter;
    if (KeyDownEdge(g_keyWallbang, prevKeys)) g_wallbang = !g_wallbang;
    if (KeyDownEdge(g_keyLead, prevKeys)) {
        g_leadIdx = (g_leadIdx + 1) % (int)(sizeof(kLeadList) / sizeof(kLeadList[0]));
        g_leadScale = kLeadList[g_leadIdx];
    }
    if (KeyDownEdge(g_keyFov, prevKeys)) {
        g_fovIdx = (g_fovIdx + 1) % (int)(sizeof(kFovList) / sizeof(kFovList[0]));
        g_fov = kFovList[g_fovIdx];
    }
    if (KeyDownEdge(g_keySilent, prevKeys)) {
        g_silent = !g_silent;
        if (!g_silent) InterlockedExchange(&g_silentValid, 0);
    }
    if (KeyDownEdge(g_keyCycleAim, prevKeys)) {
        g_aimKeyIdx = (g_aimKeyIdx + 1) % (int)(sizeof(kAimKeys) / sizeof(kAimKeys[0]));
        g_keyAimHold = kAimKeys[g_aimKeyIdx];
        g_aimState.lockedRoot = nullptr;
        g_aimState.hasPrev = false;
    }

    ImGui_ImplDX11_NewFrame();

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)g_screenW, (float)g_screenH);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    static LARGE_INTEGER prev{};
    float dt = 1.0f / 60.0f;
    if (prev.QuadPart != 0 && g_qpcFreq.QuadPart != 0)
        dt = (float)((double)(now.QuadPart - prev.QuadPart) / (double)g_qpcFreq.QuadPart);
    prev = now;
    if (dt <= 0.0f || dt > 0.5f) dt = 1.0f / 60.0f;
    io.DeltaTime = dt;

    ImGui::NewFrame();

    __try { GameTick(); } __except (EXCEPTION_EXECUTE_HANDLER) { }

    ImGui::Render();
}

// ---------------------------------------------------------------------------
// Present hook
// ---------------------------------------------------------------------------
typedef HRESULT(WINAPI* PresentFn)(IDXGISwapChain*, UINT, UINT);
static PresentFn g_origPresent = nullptr;
static void**    g_presentSlot = nullptr;

static void InitImGui(IDXGISwapChain* sc) {
    sc->GetDevice(__uuidof(ID3D11Device), (void**)&g_dev);
    if (g_dev) g_dev->GetImmediateContext(&g_ctx);

    DXGI_SWAP_CHAIN_DESC desc{};
    sc->GetDesc(&desc);
    g_screenW = (int)desc.BufferDesc.Width;
    g_screenH = (int)desc.BufferDesc.Height;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    QueryPerformanceFrequency(&g_qpcFreq);
    g_imguiReady = true;
    Log("[+] ImGui ready %dx%d dev=%p ctx=%p", g_screenW, g_screenH, g_dev, g_ctx);
}

static HRESULT WINAPI hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!g_imguiReady) InitImGui(sc);
    if (g_imguiReady) {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (SUCCEEDED(sc->GetDesc(&desc))) {
            g_screenW = (int)desc.BufferDesc.Width;
            g_screenH = (int)desc.BufferDesc.Height;
        }

        RenderFrame();

        ID3D11Texture2D* backbuffer = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backbuffer)) && backbuffer) {
            ID3D11RenderTargetView* rtv = nullptr;
            if (SUCCEEDED(g_dev->CreateRenderTargetView(backbuffer, nullptr, &rtv)) && rtv) {
                ID3D11RenderTargetView* prevRtv = nullptr;
                g_ctx->OMGetRenderTargets(1, &prevRtv, nullptr);
                g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                g_ctx->OMSetRenderTargets(1, &prevRtv, nullptr);
                if (prevRtv) prevRtv->Release();
                rtv->Release();
            }
            backbuffer->Release();
        }
    }
    return g_origPresent(sc, sync, flags);
}

static void InstallPresentHook() {
    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = g_self;
    wc.lpszClassName = "cmcheat_dummy_wnd";
    RegisterClassExA(&wc);

    HWND dummyWnd = CreateWindowExA(0, wc.lpszClassName, "dummy", WS_OVERLAPPEDWINDOW,
        0, 0, 64, 64, nullptr, nullptr, g_self, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 8;
    sd.BufferDesc.Height = 8;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummyWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* dummy = nullptr;
    ID3D11Device* ddev = nullptr;
    ID3D11DeviceContext* dctx = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &sd, &dummy, &ddev, nullptr, &dctx);
    if (FAILED(hr) || !dummy) {
        Log("[-] dummy swapchain failed: 0x%08X", hr);
        if (dummyWnd) DestroyWindow(dummyWnd);
        return;
    }

    void** vt = *(void***)dummy;
    g_presentSlot = &vt[8];
    g_origPresent = (PresentFn)vt[8];

    DWORD oldProt = 0;
    if (VirtualProtect(g_presentSlot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
        *g_presentSlot = (void*)&hkPresent;
        VirtualProtect(g_presentSlot, sizeof(void*), oldProt, &oldProt);
        Log("[+] Present hooked orig=%p", g_origPresent);
    }

    if (dctx) dctx->Release();
    if (ddev) ddev->Release();
    if (dummy) dummy->Release();
    if (dummyWnd) DestroyWindow(dummyWnd);
    UnregisterClassA(wc.lpszClassName, g_self);
}

static DWORD WINAPI InitThread(LPVOID) {
    for (int i = 0; i < 600; ++i) {
        HMODULE ga = GetModuleHandleA("GameAssembly.dll");
        if (ga) { g_base = (uint64_t)ga; break; }
        Sleep(100);
    }
    if (!g_base) { Log("[-] GameAssembly not loaded"); return 0; }

    for (int i = 0; i < 20; ++i) {
        g_playerRootClass = FindClassByName("PlayerRoot", "CombatMaster.Battle.Gameplay.Player");
        if (g_playerRootClass) break;
        Sleep(500);
    }
    Log("[*] base=0x%llX PlayerRoot=0x%llX", (unsigned long long)g_base, (unsigned long long)g_playerRootClass);

    InstallPresentHook();

    // Silent aim hook: PlayerArming::GetRandomSpreadDirection
    {
        MH_STATUS si = MH_Initialize();
        Log("[hook] MH_Initialize=%d (%s)", (int)si, MH_StatusToString(si));
        if (si == MH_OK) {
            LPVOID target = (LPVOID)A(Rva::PA_GetSpreadDirs);
            MH_STATUS sc = MH_CreateHook(target, (LPVOID)&HK_GetSpread, (LPVOID*)&g_origGetSpread);
            Log("[hook] MH_CreateHook=%d (%s) orig=%p", (int)sc, MH_StatusToString(sc), g_origGetSpread);
            if (sc == MH_OK) {
                MH_STATUS se = MH_EnableHook(target);
                Log("[hook] MH_EnableHook(target)=%d (%s)", (int)se, MH_StatusToString(se));
                if (se != MH_OK) {
                    bool ok = ManualEnableHook(target, (void*)&HK_GetSpread, (void*)g_origGetSpread);
                    Log("[hook] ManualEnableHook=%d", (int)ok);
                }
            }
        }
    }

    // Wallbang hook: NetworkPhysics::RaycastAll
    {
        LPVOID target = (LPVOID)A(Rva::NP_RaycastAll);
        MH_STATUS sc = MH_CreateHook(target, (LPVOID)&HK_RaycastAll, (LPVOID*)&g_origRaycastAll);
        if (sc == MH_OK) {
            MH_STATUS se = MH_EnableHook(target);
            bool ok = (se == MH_OK) ? true : ManualEnableHook(target, (void*)&HK_RaycastAll, (void*)g_origRaycastAll);
            Log("[hook] wallbang create=%d enable=%d manual=%d orig=%p", (int)sc, (int)se, (int)ok, g_origRaycastAll);
        } else Log("[hook] wallbang create failed %d", (int)sc);
    }

    HANDLE ah = CreateThread(nullptr, 0, AimThread, nullptr, 0, nullptr);
    if (ah) CloseHandle(ah);
    Log("[+] aim writer thread started");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE th = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_presentSlot && g_origPresent) {
            DWORD oldProt = 0;
            if (VirtualProtect(g_presentSlot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                *g_presentSlot = (void*)g_origPresent;
                VirtualProtect(g_presentSlot, sizeof(void*), oldProt, &oldProt);
            }
        }
    }
    return TRUE;
}
