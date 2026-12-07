#ifndef IDOLYPRIDE_LOCALIFY_LOG_H
#define IDOLYPRIDE_LOCALIFY_LOG_H

#include <string>
#include <jni.h>


namespace HoshimiLocal::Log {
    std::string StringFormat(const char* fmt, ...);
    void LogUnityLog(int prio, const char* fmt, ...);
    void LogFmt(int prio, const char* fmt, ...);
    void Info(const char* msg);
    void InfoFmt(const char* fmt, ...);
    void Error(const char* msg);
    void ErrorFmt(const char* fmt, ...);
    void Debug(const char* msg);
    void DebugFmt(const char* fmt, ...);

    void ShowToast(const char* text);
    void ShowToastFmt(const char* fmt, ...);
    void ToastLoop(JNIEnv *env, jclass clazz);

    // Latest detected UI screen root, consumed by the Kotlin side through ScreenRootLoop.
    void SetScreenRoot(const std::string& root);
    void ScreenRootLoop(JNIEnv *env, jclass clazz);

    // TitlePresenter visibility reported by the native hooks, consumed through TitleScreenLoop.
    void SetTitleScreenVisible(bool visible);
    void TitleScreenLoop(JNIEnv *env, jclass clazz);

    // Result of a requested native account wipe, consumed through ClearUserDataLoop.
    void SetClearUserDataResult(bool success);
    void ClearUserDataLoop(JNIEnv *env, jclass clazz);

    // Link-password sheet opening reported by the native hook, consumed through LinkPasswordSheetLoop.
    void SetLinkPasswordSheetOpened();
    void LinkPasswordSheetLoop(JNIEnv *env, jclass clazz);

    // Credentials captured from a successful password login, consumed through MigratedCredentialsLoop.
    void SetMigratedCredentials(const std::string& userId, const std::string& password);
    void MigratedCredentialsLoop(JNIEnv *env, jclass clazz);
}

#endif //IDOLYPRIDE_LOCALIFY_LOG_H
