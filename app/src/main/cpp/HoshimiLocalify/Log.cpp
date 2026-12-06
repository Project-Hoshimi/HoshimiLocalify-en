#include "Log.h"
#include "Misc.hpp"
#include <sstream>
#include <string>
#include <thread>
#include <queue>
#include <mutex>
#include <cstdarg>

#include <android/log.h>

extern JavaVM* g_javaVM;
extern jclass g_hoshimiHookMainClass;
extern jmethodID showToastMethodId;

#define GetParamStringResult(name)\
    va_list args;\
    va_start(args, fmt);\
    va_list args_copy;\
    va_copy(args_copy, args);\
    int size = vsnprintf(nullptr, 0, fmt, args_copy) + 1;\
    va_end(args_copy);\
    char* buffer = new char[size];\
    vsnprintf(buffer, size, fmt, args);\
    va_end(args);\
    std::string name(buffer);\
    delete[] buffer

namespace HoshimiLocal::Log {
    namespace {
        std::queue<std::string> showingToasts{};
        // Only the newest screen root matters: the Kotlin overlay just shows/hides a button.
        std::string pendingScreenRoot{};
        bool hasPendingScreenRoot = false;
        std::mutex screenRootMutex{};

        // Newest title-presenter visibility, and the result of a requested account wipe.
        bool pendingTitleVisible = false;
        bool hasPendingTitleVisible = false;
        std::mutex titleMutex{};

        bool pendingClearResult = false;
        bool hasPendingClearResult = false;
        std::mutex clearMutex{};

        bool pendingLinkSheetOpened = false;
        std::mutex linkSheetMutex{};

        std::string pendingMigratedUserId{};
        std::string pendingMigratedPassword{};
        bool hasPendingMigratedCredentials = false;
        std::mutex migratedCredentialsMutex{};
    }

    std::string StringFormat(const char* fmt, ...) {
        GetParamStringResult(result);
        return result;
    }

    void Log(int prio, const char* msg) {
        __android_log_write(prio, "HoshimiLocal-Native", msg);
    }

    void LogFmt(int prio, const char* fmt, ...) {
        GetParamStringResult(result);
        Log(prio, result.c_str());
    }

    void Info(const char* msg) {
        Log(ANDROID_LOG_INFO, msg);
    }

    void InfoFmt(const char* fmt, ...) {
        GetParamStringResult(result);
        Info(result.c_str());
    }

    void Error(const char* msg) {
        Log(ANDROID_LOG_ERROR, msg);
    }

    void ErrorFmt(const char* fmt, ...) {
        GetParamStringResult(result);
        Error(result.c_str());
    }

    void Debug(const char* msg) {
        Log(ANDROID_LOG_DEBUG, msg);
    }

    void DebugFmt(const char* fmt, ...) {
        GetParamStringResult(result);
        Debug(result.c_str());
    }

    void LogUnityLog(int prio, const char* fmt, ...) {
        GetParamStringResult(result);
        __android_log_write(prio, "IdolyprideLog", result.c_str());
    }

    /*
    void ShowToastJNI(const char* text) {
        DebugFmt("Toast: %s", text);

        std::thread([text](){
            auto env = Misc::GetJNIEnv();
            if (!env) {
                return;
            }

            jclass& kotlinClass = g_hoshimiHookMainClass;
            if (!kotlinClass) {
                g_javaVM->DetachCurrentThread();
                return;
            }
            jmethodID& methodId = showToastMethodId;
            if (!methodId) {
                g_javaVM->DetachCurrentThread();
                return;
            }
            jstring param = env->NewStringUTF(text);
            env->CallStaticVoidMethod(kotlinClass, methodId, param);

            g_javaVM->DetachCurrentThread();
        }).detach();
    }*/
    void ShowToast(const std::string& text) {
        showingToasts.push(text);
    }

    void ShowToast(const char* text) {
        // DebugFmt("Toast: %s", text);
        return ShowToast(std::string(text));
    }

    void ShowToastFmt(const char* fmt, ...) {
        GetParamStringResult(result);
        ShowToast(result);
    }

    std::string GetQueuedToast() {
        if (showingToasts.empty()) {
            return "";
        }
        const auto ret = showingToasts.front();
        showingToasts.pop();
        return ret;
    }

    void ToastLoop(JNIEnv *env, jclass clazz) {
        const auto toastString = GetQueuedToast();
        if (toastString.empty()) return;

        static auto _showToastMethodId = env->GetStaticMethodID(clazz, "showToast", "(Ljava/lang/String;)V");

        if (env && clazz && _showToastMethodId) {
            jstring param = env->NewStringUTF(toastString.c_str());
            env->CallStaticVoidMethod(clazz, _showToastMethodId, param);
            env->DeleteLocalRef(param);
        }
        else {
            _showToastMethodId = env->GetStaticMethodID(clazz, "showToast", "(Ljava/lang/String;)V");
        }
    }

    void SetScreenRoot(const std::string& root) {
        if (root.empty()) return;
        std::lock_guard<std::mutex> guard(screenRootMutex);
        pendingScreenRoot = root;
        hasPendingScreenRoot = true;
    }

    // Mirrors ToastLoop: drains the newest detected screen root to the Kotlin overlay.
    void ScreenRootLoop(JNIEnv *env, jclass clazz) {
        if (!env || !clazz) return;

        std::string root;
        {
            std::lock_guard<std::mutex> guard(screenRootMutex);
            if (!hasPendingScreenRoot) return;
            root = pendingScreenRoot;
            hasPendingScreenRoot = false;
            pendingScreenRoot.clear();
        }

        static auto onScreenRootChangedMethodId =
            env->GetStaticMethodID(clazz, "onScreenRootChanged", "(Ljava/lang/String;)V");
        if (!onScreenRootChangedMethodId) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            Debug("ScreenRootLoop: onScreenRootChanged is missing");
            return;
        }

        jstring param = env->NewStringUTF(root.c_str());
        if (!param) return;
        env->CallStaticVoidMethod(clazz, onScreenRootChangedMethodId, param);
        env->DeleteLocalRef(param);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            DebugFmt("ScreenRootLoop: onScreenRootChanged threw for %s", root.c_str());
        }
    }

    void SetTitleScreenVisible(bool visible) {
        std::lock_guard<std::mutex> guard(titleMutex);
        pendingTitleVisible = visible;
        hasPendingTitleVisible = true;
    }

    // Drains the newest title-presenter visibility to ServerSwitchOverlay.
    void TitleScreenLoop(JNIEnv *env, jclass clazz) {
        if (!env || !clazz) return;

        bool visible;
        {
            std::lock_guard<std::mutex> guard(titleMutex);
            if (!hasPendingTitleVisible) return;
            visible = pendingTitleVisible;
            hasPendingTitleVisible = false;
        }

        static auto onTitleScreenChangedMethodId =
            env->GetStaticMethodID(clazz, "onTitleScreenChanged", "(Z)V");
        if (!onTitleScreenChangedMethodId) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            Debug("TitleScreenLoop: onTitleScreenChanged is missing");
            return;
        }

        env->CallStaticVoidMethod(
            clazz, onTitleScreenChangedMethodId, visible ? JNI_TRUE : JNI_FALSE
        );
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            DebugFmt("TitleScreenLoop: onTitleScreenChanged threw for %d", visible ? 1 : 0);
        }
    }

    void SetClearUserDataResult(bool success) {
        std::lock_guard<std::mutex> guard(clearMutex);
        pendingClearResult = success;
        hasPendingClearResult = true;
    }

    // Drains the result of a requested account wipe to ServerProfileStore.
    void ClearUserDataLoop(JNIEnv *env, jclass clazz) {
        if (!env || !clazz) return;

        bool success;
        {
            std::lock_guard<std::mutex> guard(clearMutex);
            if (!hasPendingClearResult) return;
            success = pendingClearResult;
            hasPendingClearResult = false;
        }

        static auto onClearUserDataDoneMethodId =
            env->GetStaticMethodID(clazz, "onClearUserDataDone", "(Z)V");
        if (!onClearUserDataDoneMethodId) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            Debug("ClearUserDataLoop: onClearUserDataDone is missing");
            return;
        }

        env->CallStaticVoidMethod(
            clazz, onClearUserDataDoneMethodId, success ? JNI_TRUE : JNI_FALSE
        );
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            DebugFmt("ClearUserDataLoop: onClearUserDataDone threw for %d", success ? 1 : 0);
        }
    }

    void SetLinkPasswordSheetOpened() {
        std::lock_guard<std::mutex> guard(linkSheetMutex);
        pendingLinkSheetOpened = true;
    }

    // Drains the link-password sheet opening to the Kotlin side.
    void LinkPasswordSheetLoop(JNIEnv *env, jclass clazz) {
        if (!env || !clazz) return;

        {
            std::lock_guard<std::mutex> guard(linkSheetMutex);
            if (!pendingLinkSheetOpened) return;
            pendingLinkSheetOpened = false;
        }

        static auto onLinkPasswordSheetOpenedMethodId =
            env->GetStaticMethodID(clazz, "onLinkPasswordSheetOpened", "()V");
        if (!onLinkPasswordSheetOpenedMethodId) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            Debug("LinkPasswordSheetLoop: onLinkPasswordSheetOpened is missing");
            return;
        }

        env->CallStaticVoidMethod(clazz, onLinkPasswordSheetOpenedMethodId);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }

    void SetMigratedCredentials(const std::string& userId, const std::string& password) {
        std::lock_guard<std::mutex> guard(migratedCredentialsMutex);
        pendingMigratedUserId = userId;
        pendingMigratedPassword = password;
        hasPendingMigratedCredentials = true;
    }

    // Drains the credentials of a successful password login to the Kotlin side.
    void MigratedCredentialsLoop(JNIEnv *env, jclass clazz) {
        if (!env || !clazz) return;

        std::string userId;
        std::string password;
        {
            std::lock_guard<std::mutex> guard(migratedCredentialsMutex);
            if (!hasPendingMigratedCredentials) return;
            userId = pendingMigratedUserId;
            password = pendingMigratedPassword;
            hasPendingMigratedCredentials = false;
        }

        static auto onLinkPasswordMigratedMethodId =
            env->GetStaticMethodID(clazz, "onLinkPasswordMigrated",
                                   "(Ljava/lang/String;Ljava/lang/String;)V");
        if (!onLinkPasswordMigratedMethodId) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            Debug("MigratedCredentialsLoop: onLinkPasswordMigrated is missing");
            std::lock_guard<std::mutex> guard(migratedCredentialsMutex);
            pendingMigratedUserId.clear();
            pendingMigratedPassword.clear();
            return;
        }

        jstring userIdParam = env->NewStringUTF(userId.c_str());
        jstring passwordParam = env->NewStringUTF(password.c_str());
        if (userIdParam && passwordParam) {
            env->CallStaticVoidMethod(clazz, onLinkPasswordMigratedMethodId, userIdParam, passwordParam);
        }
        if (userIdParam) env->DeleteLocalRef(userIdParam);
        if (passwordParam) env->DeleteLocalRef(passwordParam);
        if (env->ExceptionCheck()) env->ExceptionClear();

        std::lock_guard<std::mutex> guard(migratedCredentialsMutex);
        pendingMigratedUserId.clear();
        pendingMigratedPassword.clear();
    }
}
