#include <jni.h>
#include <android/log.h>
#include <thread>
#include <cstring>
#include <unistd.h>
#include <dlfcn.h>
#include "zygisk.hpp"

#define TAG "ViceESP"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define TARGET_PACKAGE "com.jarvigames.viceonline"

using zygisk::Api;
using zygisk::AppSpecializeArgs;

extern void StartESP();

class ViceESPModule : public zygisk::ModuleBase {
public:
    void onLoad(Api *api, JNIEnv *env) override { this->api = api; this->env = env; }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        const char *pkg = env->GetStringUTFChars(args->nice_name, nullptr);
        if (pkg && strcmp(pkg, TARGET_PACKAGE) == 0) enable = true;
        if (pkg) env->ReleaseStringUTFChars(args->nice_name, pkg);
    }

    void postAppSpecialize(const AppSpecializeArgs *) override {
        if (!enable) { api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY); return; }
        std::thread([] {
            for (int i = 0; i < 100; ++i) {
                if (dlopen("libil2cpp.so", RTLD_NOW)) break;
                usleep(100000);
            }
            StartESP();
        }).detach();
    }
private:
    Api *api = nullptr; JNIEnv *env = nullptr; bool enable = false;
};

REGISTER_ZYGISK_MODULE(ViceESPModule)
