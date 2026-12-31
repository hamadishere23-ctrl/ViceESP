#include <jni.h>
#include <android/log.h>
#include <dlfcn.h>
#include <dobby.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <atomic>
#include <string>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#define TAG "ViceESP"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

const uintptr_t RVA_Camera_get_main       = 0x35614f8;
const uintptr_t RVA_WorldToScreenPoint    = 0x36f40b8;
const uintptr_t RVA_CharacterLinker_Local = 0x232147c;
const uintptr_t RVA_PlayerNetAdapter_Init = 0x24e2a38;

const uintptr_t OFF_PNA_LINKER   = 0x48;
const uintptr_t OFF_PNA_POS      = 0x50;
const uintptr_t OFF_PNA_HP       = 0x80;
const uintptr_t OFF_LINKER_ID    = 0x20;
const uintptr_t OFF_LINKER_CANVAS= 0x80;
const uintptr_t OFF_PPA_POS      = 0x68;
const uintptr_t OFF_HP_CUR       = 0x68;
const uintptr_t OFF_HP_MAX       = 0x6a;
const uintptr_t OFF_HP_DEAD      = 0x6e;
const uintptr_t OFF_CANVAS_NAME  = 0x210;

struct Vector3 { float x, y, z; };
struct Vector2 { float x, y; };

using fn_get_main_t = void*(*)();
using fn_w2s_t      = Vector2(*)(void*, Vector3);
using fn_local_t    = void*(*)();
using fn_init_t     = void(*)(void*, bool);

fn_get_main_t Camera_get_main = nullptr;
fn_w2s_t      WorldToScreenPoint = nullptr;
fn_local_t    GetLocalLinker = nullptr;
fn_init_t     orig_player_init = nullptr;

void* g_players[256] = {};
std::atomic<int> g_player_count{0};
uintptr_t base = 0;

std::string ReadStr(void* s) {
    if (!s) return "";
    int len = *(int*)((uintptr_t)s + 0x10);
    if (len <= 0 || len > 64) return "";
    uint16_t* p = (uint16_t*)((uintptr_t)s + 0x14);
    std::string out; out.reserve(len);
    for (int i = 0; i < len; i++) {
        uint16_t c = p[i];
        out += (c < 128) ? (char)c : '?';
    }
    return out;
}

uintptr_t FindLibBase(const char* name) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, name)) {
            uintptr_t b = strtoull(line, nullptr, 16);
            fclose(f);
            return b;
        }
    }
    fclose(f);
    return 0;
}

void hook_player_init(void* self, bool flag) {
    if (self) {
        int n = g_player_count.load();
        bool exists = false;
        for (int i = 0; i < n; i++) if (g_players[i] == self) { exists = true; break; }
        if (!exists && n < 256) {
            g_players[n] = self;
            g_player_count.store(n + 1);
        }
    }
    if (orig_player_init) orig_player_init(self, flag);
}

void DrawESP() {
    if (!Camera_get_main || !WorldToScreenPoint) return;
    void* cam = Camera_get_main();
    if (!cam) return;

    uint32_t localId = 0;
    if (GetLocalLinker) {
        void* l = GetLocalLinker();
        if (l) localId = *(uint32_t*)((uintptr_t)l + OFF_LINKER_ID);
    }

    ImDrawList* d = ImGui::GetBackgroundDrawList();
    int n = g_player_count.load();

    for (int i = 0; i < n; i++) {
        void* adapter = g_players[i];
        if (!adapter) continue;

        void* linker = *(void**)((uintptr_t)adapter + OFF_PNA_LINKER);
        void* posAda = *(void**)((uintptr_t)adapter + OFF_PNA_POS);
        void* hpSync = *(void**)((uintptr_t)adapter + OFF_PNA_HP);
        if (!linker || !posAda || !hpSync) continue;

        uint32_t id = *(uint32_t*)((uintptr_t)linker + OFF_LINKER_ID);
        if (!id || id == localId) continue;

        int16_t hp = *(int16_t*)((uintptr_t)hpSync + OFF_HP_CUR);
        int16_t maxHp = *(int16_t*)((uintptr_t)hpSync + OFF_HP_MAX);
        bool dead = *(bool*)((uintptr_t)hpSync + OFF_HP_DEAD);
        if (dead || hp <= 0 || maxHp <= 0) continue;

        Vector3 wp = *(Vector3*)((uintptr_t)posAda + OFF_PPA_POS);
        Vector2 sp = WorldToScreenPoint(cam, wp);
        if (sp.x < 0 || sp.y < 0) continue;

        std::string name;
        void* canvas = *(void**)((uintptr_t)linker + OFF_LINKER_CANVAS);
        if (canvas) name = ReadStr(*(void**)((uintptr_t)canvas + OFF_CANVAS_NAME));

        float dist = sqrtf(wp.x*wp.x + wp.y*wp.y + wp.z*wp.z);
        if (dist > 300.0f) continue;
        float bh = 1300.0f / dist, bw = bh * 0.45f;

        d->AddRect(ImVec2(sp.x - bw/2, sp.y - bh), ImVec2(sp.x + bw/2, sp.y), IM_COL32(255,40,40,255), 0, 0, 1.6f);
        float pct = (float)hp / (float)maxHp;
        d->AddRectFilled(ImVec2(sp.x - bw/2 - 6, sp.y - bh*pct), ImVec2(sp.x - bw/2 - 2, sp.y), IM_COL32(0,255,0,255));
        if (!name.empty()) d->AddText(ImVec2(sp.x - bw/2, sp.y - bh - 16), IM_COL32(255,255,255,255), name.c_str());
    }
}

bool imgui_ok = false;
void RenderFrame(int w, int h) {
    if (!imgui_ok) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float)w, (float)h);
        io.IniFilename = nullptr;
        ImGui_ImplOpenGL3_Init("#version 300 es");
        ImGui::GetStyle().ScaleAllSizes(2.0f);
        imgui_ok = true;
    }
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    DrawESP();
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    EGLint w = 0, h = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &w);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &h);
    if (w > 0 && h > 0) RenderFrame(w, h);
    return orig_eglSwapBuffers(dpy, surf);
}

void StartESP() {
    base = FindLibBase("libil2cpp.so");
    if (!base) { LOGI("libil2cpp not found"); return; }
    LOGI("libil2cpp base=%p", (void*)base);

    Camera_get_main    = (fn_get_main_t)(base + RVA_Camera_get_main);
    WorldToScreenPoint = (fn_w2s_t)(base + RVA_WorldToScreenPoint);
    GetLocalLinker     = (fn_local_t)(base + RVA_CharacterLinker_Local);

    void* pInit = (void*)(base + RVA_PlayerNetAdapter_Init);
    if (DobbyHook(pInit, (void*)hook_player_init, (void**)&orig_player_init) != 0)
        LOGI("DobbyHook PlayerNetAdapter_Init failed");
    else
        LOGI("Hooked PlayerNetAdapter_Init");

    void* egl = DobbySymbolResolver("libEGL.so", "eglSwapBuffers");
    if (egl) {
        DobbyHook(egl, (void*)hook_eglSwapBuffers, (void**)&orig_eglSwapBuffers);
        LOGI("Hooked eglSwapBuffers");
    }

    LOGI("ESP initialized");
}
