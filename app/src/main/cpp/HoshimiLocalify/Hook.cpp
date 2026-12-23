#include "shadowhook.h"
#include <android/log.h>
#include "Hook.h"
#include "Plugin.h"
#include "Log.h"
#include "../deps/UnityResolve/UnityResolve.hpp"
#include "Il2cppUtils.hpp"
#include "PrivateServer.hpp"
#include "Local.h"
#include "MasterLocal.h"
#include "StoryDict.hpp"
#include "RenderResolution.hpp"
#include "GraphicsQuality.hpp"
#include <unordered_set>
#include <unordered_map>
#include <optional>
#include <vector>
#include <algorithm>
#include <cstring>
#include "camera/camera.hpp"
#include "config/Config.hpp"
// #include <jni.h>
#include <thread>
#include <mutex>
#include <map>
#include <set>
#include <sstream>
#include <fstream>
#include <chrono>
#include <nlohmann/json.hpp>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

std::unordered_set<void*> hookedStubs{};
extern std::filesystem::path hoshimiLocalPath;

// Defined in libHoshimiLocalify.cpp; set by HoshimiHookMain.requestClearUserData.
extern std::atomic<bool> g_clearUserDataRequested;

// Defined in libHoshimiLocalify.cpp; set by HoshimiHookMain.fillLinkCredentials.
extern bool TakePendingLinkFill(std::string* userId, std::string* password);


#define DEFINE_HOOK(returnType, name, params)                                                      \
	using name##_Type = returnType(*) params;                                                      \
	name##_Type name##_Addr = nullptr;                                                             \
	name##_Type name##_Orig = nullptr;                                                             \
	returnType name##_Hook params

#define ADD_HOOK(name, addr)                                                                       \
	name##_Addr = reinterpret_cast<name##_Type>(addr);                                             \
	if (addr) {                                                                                    \
    	auto stub = hookInstaller->InstallHook(reinterpret_cast<void*>(addr),                      \
                                               reinterpret_cast<void*>(name##_Hook),               \
                                               reinterpret_cast<void**>(&name##_Orig));            \
        if (stub == NULL) {                                                                        \
            int error_num = shadowhook_get_errno();                                                \
            const char *error_msg = shadowhook_to_errmsg(error_num);                               \
            Log::ErrorFmt("ADD_HOOK: %s at %p failed: %s", #name, addr, error_msg);                \
        }                                                                                          \
        else {                                                                                     \
            hookedStubs.emplace(stub);                                                             \
            HoshimiLocal::Log::InfoFmt("ADD_HOOK: %s at %p", #name, addr);                         \
        }                                                                                          \
    }                                                                                              \
    else HoshimiLocal::Log::ErrorFmt("Hook failed: %s is NULL", #name, addr);                      \
    if (Config::lazyInit) UnityResolveProgress::classProgress.current++

/*
void UnHookAll() {
    for (const auto i: hookedStubs) {
        int result = shadowhook_unhook(i);
        if(result != 0)
        {
            int error_num = shadowhook_get_errno();
            const char *error_msg = shadowhook_to_errmsg(error_num);
            HoshimiLocal::Log::ErrorFmt("unhook failed: %d - %s", error_num, error_msg);
        }
    }
}*/

namespace HoshimiLocal::HookMain {
    using Il2cppString = UnityResolve::UnityType::String;

    void LogImageResourceDebug(const char* source, void* component, const std::string& assetName, bool replaced) {
        if (!Config::debugImageResourceLog || assetName.empty()) return;
        Log::DebugFmt("ResourceDebug[%s]: asset=%s replaced=%d component=%p",
                      source, assetName.c_str(), replaced ? 1 : 0, component);
    }

    struct ImageDebugRect {
        float x;
        float y;
        float width;
        float height;
    };

    struct ImageDebugVector2 {
        float x;
        float y;
    };

    struct ImageDebugVector4 {
        float x;
        float y;
        float z;
        float w;
    };

    struct ImageColor32 {
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t a;
    };

    void LogSpriteReplacementDebug(const char* source, void* component, const std::string& assetName,
                                   void* originalSprite, void* replacementSprite) {
        if (!Config::debugImageResourceLog || !originalSprite || !replacementSprite) return;

        using GetRectInjected = void(*)(void*, ImageDebugRect*, void*);
        using GetVector2Injected = void(*)(void*, ImageDebugVector2*, void*);
        using GetVector4Injected = void(*)(void*, ImageDebugVector4*, void*);

        static auto getRect = reinterpret_cast<GetRectInjected>(Il2cppUtils::GetMethodPointer(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_rect_Injected", {"UnityEngine.Rect&"}));
        static auto getPivot = reinterpret_cast<GetVector2Injected>(Il2cppUtils::GetMethodPointer(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_pivot_Injected", {"UnityEngine.Vector2&"}));
        static auto getBorder = reinterpret_cast<GetVector4Injected>(Il2cppUtils::GetMethodPointer(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_border_Injected", {"UnityEngine.Vector4&"}));
        static auto getPixelsPerUnit = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_pixelsPerUnit");
        static auto getTexture = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_texture");
        static auto getTextureRect = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_textureRect");
        static auto getWidth = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "get_width");
        static auto getHeight = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "get_height");
        static auto getRectTransform = Il2cppUtils::GetMethod(
                "UnityEngine.UI.dll", "UnityEngine.UI", "Graphic", "get_rectTransform");
        static auto getUiRect = reinterpret_cast<GetRectInjected>(Il2cppUtils::GetMethodPointer(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect_Injected", {"UnityEngine.Rect&"}));

        ImageDebugRect originalRect{};
        ImageDebugRect replacementRect{};
        ImageDebugRect originalTextureRect{};
        ImageDebugRect replacementTextureRect{};
        ImageDebugRect uiRect{};
        ImageDebugVector2 originalPivot{};
        ImageDebugVector2 replacementPivot{};
        ImageDebugVector4 originalBorder{};
        ImageDebugVector4 replacementBorder{};

        if (getRect) {
            getRect(originalSprite, &originalRect, nullptr);
            getRect(replacementSprite, &replacementRect, nullptr);
        }
        if (getPivot) {
            getPivot(originalSprite, &originalPivot, nullptr);
            getPivot(replacementSprite, &replacementPivot, nullptr);
        }
        if (getBorder) {
            getBorder(originalSprite, &originalBorder, nullptr);
            getBorder(replacementSprite, &replacementBorder, nullptr);
        }

        float originalPpu = getPixelsPerUnit ? getPixelsPerUnit->Invoke<float>(originalSprite) : 0.0f;
        float replacementPpu = getPixelsPerUnit ? getPixelsPerUnit->Invoke<float>(replacementSprite) : 0.0f;
        if (getTextureRect) {
            originalTextureRect = getTextureRect->Invoke<ImageDebugRect>(originalSprite);
            replacementTextureRect = getTextureRect->Invoke<ImageDebugRect>(replacementSprite);
        }
        void* originalTexture = getTexture ? getTexture->Invoke<void*>(originalSprite) : nullptr;
        void* replacementTexture = getTexture ? getTexture->Invoke<void*>(replacementSprite) : nullptr;
        int originalTextureWidth = originalTexture && getWidth ? getWidth->Invoke<int>(originalTexture) : 0;
        int originalTextureHeight = originalTexture && getHeight ? getHeight->Invoke<int>(originalTexture) : 0;
        int replacementTextureWidth = replacementTexture && getWidth ? getWidth->Invoke<int>(replacementTexture) : 0;
        int replacementTextureHeight = replacementTexture && getHeight ? getHeight->Invoke<int>(replacementTexture) : 0;

        if (component && getRectTransform && getUiRect) {
            auto rectTransform = getRectTransform->Invoke<void*>(component);
            if (rectTransform) getUiRect(rectTransform, &uiRect, nullptr);
        }

        Log::DebugFmt(
                "SpriteDebug[%s]: asset=%s originalRect=%.1fx%.1f replacementRect=%.1fx%.1f "
                "originalTextureRect=%.1fx%.1f replacementTextureRect=%.1fx%.1f "
                "originalTexture=%dx%d replacementTexture=%dx%d originalPPU=%.2f replacementPPU=%.2f "
                "originalPivot=(%.1f,%.1f) replacementPivot=(%.1f,%.1f) "
                "originalBorder=(%.1f,%.1f,%.1f,%.1f) replacementBorder=(%.1f,%.1f,%.1f,%.1f) uiRect=%.1fx%.1f",
                source, assetName.c_str(), originalRect.width, originalRect.height,
                replacementRect.width, replacementRect.height,
                originalTextureRect.width, originalTextureRect.height,
                replacementTextureRect.width, replacementTextureRect.height,
                originalTextureWidth, originalTextureHeight,
                replacementTextureWidth, replacementTextureHeight, originalPpu, replacementPpu,
                originalPivot.x, originalPivot.y, replacementPivot.x, replacementPivot.y,
                originalBorder.x, originalBorder.y, originalBorder.z, originalBorder.w,
                replacementBorder.x, replacementBorder.y, replacementBorder.z, replacementBorder.w,
                uiRect.width, uiRect.height);
    }

    using LiveUtility_LoadLiveResult_Type = void(*)(void* data, void* method);
    LiveUtility_LoadLiveResult_Type LiveUtility_LoadLiveResult_Call = nullptr;

    UnityResolve::UnityType::String* environment_get_stacktrace() {
        /*
        static auto mtd = Il2cppUtils::GetMethod("mscorlib.dll", "System",
                                                 "Environment", "get_StackTrace");
        return mtd->Invoke<UnityResolve::UnityType::String*>();*/
        const auto pClass = Il2cppUtils::GetClass("mscorlib.dll", "System.Diagnostics",
                                                  "StackTrace");

        const auto ctor_mtd = Il2cppUtils::GetMethod("mscorlib.dll", "System.Diagnostics",
                                                     "StackTrace", ".ctor");
        const auto toString_mtd = Il2cppUtils::GetMethod("mscorlib.dll", "System.Diagnostics",
                                                         "StackTrace", "ToString");

        const auto klassInstance = pClass->New<void*>();
        ctor_mtd->Invoke<void>(klassInstance);
        return toString_mtd->Invoke<Il2cppString*>(klassInstance);
    }

    DEFINE_HOOK(void, Internal_LogException, (void* ex, void* obj)) {
        Internal_LogException_Orig(ex, obj);
        if (!ex) return;
        static auto Exception_ToString = Il2cppUtils::GetMethod("mscorlib.dll", "System", "Exception", "ToString");
        if (!Exception_ToString) return;
        Log::LogUnityLog(ANDROID_LOG_ERROR, "UnityLog - Internal_LogException:\n%s", Exception_ToString->Invoke<Il2cppString*>(ex)->ToString().c_str());
    }

    DEFINE_HOOK(void, Internal_Log, (int logType, int logOption, UnityResolve::UnityType::String* content, void* context)) {
        Internal_Log_Orig(logType, logOption, content, context);
        if (!content) return;
        // 2022.3.21f1
        Log::LogUnityLog(ANDROID_LOG_VERBOSE, "Internal_Log:\n%s", content->ToString().c_str());
    }

    bool IsNativeObjectAlive(void* obj) {
        if (!obj) return false;
        static UnityResolve::Method* IsNativeObjectAliveMtd = nullptr;
        if (!IsNativeObjectAliveMtd) IsNativeObjectAliveMtd = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine",
                                                                                     "Object", "IsNativeObjectAlive");
        if (!IsNativeObjectAliveMtd) return false;
        return IsNativeObjectAliveMtd->Invoke<bool>(obj);
    }

    // Saved logins. Typed link credentials are captured from the request setters and only handed
    // to Kotlin once the password login actually succeeds. Never log any of these values.
    namespace SavedLogin {
        std::mutex credentialMutex{};
        std::string pendingUserId{};
        std::string pendingPassword{};
        std::chrono::steady_clock::time_point pendingSetAt{};
        // Weak il2cpp GC handle (il2cpp_gchandle_new_weakref) to the open link-password sheet. A raw
        // managed pointer is not rooted and can be freed by the GC before a queued Kotlin fill runs;
        // a weak handle stays valid to query and goes null once the object is gone. 0 = no sheet.
        std::atomic<uint32_t> linkSheetHandle{0};

        // Reads an instance field by name through the il2cpp field API (no hard-coded offsets).
        void* ReadObjectField(void* object, const char* fieldName) {
            if (!object) return nullptr;
            const auto klass = Il2cppUtils::get_class_from_instance(object);
            if (!klass) return nullptr;
            const auto field = UnityResolve::Invoke<void*>(
                    "il2cpp_class_get_field_from_name", klass, fieldName);
            if (!field) return nullptr;
            void* value = nullptr;
            UnityResolve::Invoke<void>("il2cpp_field_get_value", object, field, &value);
            return value;
        }

        // Reads a SolisInputField's text, resolved the same way ApplyPendingLinkFill resolves
        // set_Text. Returns false when the getter cannot be resolved or the field is missing.
        bool ReadInputFieldText(void* fieldObject, std::string* out) {
            if (!fieldObject) return false;
            static auto getText = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common",
                                                         "SolisInputField", "get_Text");
            if (!getText) return false;
            const auto text = getText->Invoke<Il2cppString*>(fieldObject);
            if (!text) return false;
            *out = text->ToString();
            return true;
        }

        // Forwards the pending pair to Kotlin if it is fresh (<10 min) and both parts are set.
        // The pair is cleared whether it was consumed or found stale, so credentials never linger.
        void ConsumePendingCredentials() {
            std::string userId;
            std::string password;
            {
                std::lock_guard<std::mutex> guard(credentialMutex);
                if (pendingUserId.empty() || pendingPassword.empty()) return;
                if (std::chrono::steady_clock::now() - pendingSetAt >
                        std::chrono::minutes(10)) {
                    // Stale pair: drop it instead of keeping credentials in memory.
                    pendingUserId.clear();
                    pendingPassword.clear();
                    return;
                }
                userId = pendingUserId;
                password = pendingPassword;
                pendingUserId.clear();
                pendingPassword.clear();
            }
            HoshimiLocal::Log::SetMigratedCredentials(userId, password);
        }

        // Snapshots both sheet input fields into the pending pair. Called from the sheet's
        // per-field input callbacks; stores nothing when a field or the getter is unresolvable.
        void CaptureSheetInput(void* self) {
            if (!self) return;
            auto* userIdInput = ReadObjectField(self, "_userIdInputField");
            auto* passwordInput = ReadObjectField(self, "_passwordInputField");
            std::string userId;
            std::string password;
            if (!ReadInputFieldText(userIdInput, &userId)) return;
            if (!ReadInputFieldText(passwordInput, &password)) return;
            if (userId.empty() || password.empty()) return;
            {
                std::lock_guard<std::mutex> guard(credentialMutex);
                pendingUserId = userId;
                pendingPassword = password;
                pendingSetAt = std::chrono::steady_clock::now();
            }
        }
    }

    DEFINE_HOOK(void, MigrationMigratePasswordRequest_set_UserId,
                (void* self, Il2cppString* value, void* method)) {
        if (MigrationMigratePasswordRequest_set_UserId_Orig) {
            MigrationMigratePasswordRequest_set_UserId_Orig(self, value, method);
        }
        if (!value) return;
        const auto text = value->ToString();
        std::lock_guard<std::mutex> guard(SavedLogin::credentialMutex);
        SavedLogin::pendingUserId = text;
        SavedLogin::pendingSetAt = std::chrono::steady_clock::now();
    }

    DEFINE_HOOK(void, MigrationMigratePasswordRequest_set_Password,
                (void* self, Il2cppString* value, void* method)) {
        if (MigrationMigratePasswordRequest_set_Password_Orig) {
            MigrationMigratePasswordRequest_set_Password_Orig(self, value, method);
        }
        if (!value) return;
        const auto text = value->ToString();
        std::lock_guard<std::mutex> guard(SavedLogin::credentialMutex);
        SavedLogin::pendingPassword = text;
        SavedLogin::pendingSetAt = std::chrono::steady_clock::now();
    }

    DEFINE_HOOK(void, CodeTakeOverActionSheetView_b__10_0,
                (void* self, Il2cppString* x, void* method)) {
        if (CodeTakeOverActionSheetView_b__10_0_Orig) {
            CodeTakeOverActionSheetView_b__10_0_Orig(self, x, method);
        }
        SavedLogin::CaptureSheetInput(self);
    }

    DEFINE_HOOK(void, CodeTakeOverActionSheetView_b__10_1,
                (void* self, Il2cppString* x, void* method)) {
        if (CodeTakeOverActionSheetView_b__10_1_Orig) {
            CodeTakeOverActionSheetView_b__10_1_Orig(self, x, method);
        }
        SavedLogin::CaptureSheetInput(self);
    }

    DEFINE_HOOK(void, CodeTakeOverActionSheetView_SetEvent, (void* self, void* method)) {
        if (CodeTakeOverActionSheetView_SetEvent_Orig) {
            CodeTakeOverActionSheetView_SetEvent_Orig(self, method);
        }
        {
            std::lock_guard<std::mutex> guard(SavedLogin::credentialMutex);
            // A newly opened sheet starts fresh; never carry a pair across sheets.
            SavedLogin::pendingUserId.clear();
            SavedLogin::pendingPassword.clear();
        }
        if (!self) return;
        const auto handle = UnityResolve::Invoke<uint32_t, void*, bool>(
                "il2cpp_gchandle_new_weakref", self, false);
        const auto oldHandle = SavedLogin::linkSheetHandle.exchange(handle);
        if (oldHandle) {
            UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", oldHandle);
        }
        if (handle) HoshimiLocal::Log::SetLinkPasswordSheetOpened();
    }

    // Applies credentials requested by Kotlin to the open link-password sheet on the Unity main thread.
    void ApplyPendingLinkFill() {
        std::string userId;
        std::string password;
        if (!TakePendingLinkFill(&userId, &password)) return;

        const auto handle = SavedLogin::linkSheetHandle.load();
        void* view = handle
                ? UnityResolve::Invoke<void*, uint32_t>("il2cpp_gchandle_get_target", handle)
                : nullptr;
        if (!view || !IsNativeObjectAlive(view)) {
            HoshimiLocal::Log::Info("SavedLogin: sheet gone; fill dropped");
            uint32_t expected = handle;
            if (expected &&
                    SavedLogin::linkSheetHandle.compare_exchange_strong(expected, 0)) {
                UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", expected);
            }
            return;
        }

        static auto setText = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common",
                                                     "SolisInputField", "set_Text",
                                                     {"System.String"});
        if (!setText) return;

        const auto fillField = [&](const char* fieldName, const std::string& text) {
            auto* input = SavedLogin::ReadObjectField(view, fieldName);
            if (!input || !IsNativeObjectAlive(input)) return;
            setText->Invoke<void>(input, Il2cppString::New(text));
        };
        fillField("_userIdInputField", userId);
        fillField("_passwordInputField", password);
        HoshimiLocal::Log::Info("SavedLogin: filled link credentials");
    }

    UnityResolve::UnityType::Camera* mainCameraCache = nullptr;
    UnityResolve::UnityType::Transform* cameraTransformCache = nullptr;
    void CheckAndUpdateMainCamera() {
        if (!Config::enableFreeCamera) return;
        if (IsNativeObjectAlive(mainCameraCache) && IsNativeObjectAlive(cameraTransformCache)) return;

        mainCameraCache = UnityResolve::UnityType::Camera::GetMain();
        cameraTransformCache = mainCameraCache->GetTransform();
    }

    Il2cppUtils::Resolution_t GetResolution() {
        static auto GetResolution = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine",
                                                           "Screen", "get_currentResolution");
        return GetResolution->Invoke<Il2cppUtils::Resolution_t>();
    }

    Il2cppString* ToJsonStr(void* object) {
        static Il2cppString* (*toJsonStr)(void*) = nullptr;
		if (!toJsonStr) {
			toJsonStr = reinterpret_cast<Il2cppString * (*)(void*)>(Il2cppUtils::GetMethodPointer("Newtonsoft.Json.dll", "Newtonsoft.Json",
                "JsonConvert", "SerializeObject", { "*" }));
        }
        if (!toJsonStr) {
			return nullptr;
        }
		return toJsonStr(object);
    }

    DEFINE_HOOK(void, Unity_set_fieldOfView, (UnityResolve::UnityType::Camera* self, float value)) {
        if (Config::enableFreeCamera) {
            if (self == mainCameraCache) {
                value = IPCamera::baseCamera.fov;
            }
        }
        Unity_set_fieldOfView_Orig(self, value);
    }

    DEFINE_HOOK(float, Unity_get_fieldOfView, (UnityResolve::UnityType::Camera* self)) {
        if (Config::enableFreeCamera) {
            if (self == mainCameraCache) {
                static auto get_orthographic = reinterpret_cast<bool (*)(void*)>(Il2cppUtils::il2cpp_resolve_icall(
                        "UnityEngine.Camera::get_orthographic()"
                ));
                static auto set_orthographic = reinterpret_cast<bool (*)(void*, bool)>(Il2cppUtils::il2cpp_resolve_icall(
                        "UnityEngine.Camera::set_orthographic(System.Boolean)"
                ));

                for (const auto& i : UnityResolve::UnityType::Camera::GetAllCamera()) {
                    // Log::DebugFmt("get_orthographic: %d", get_orthographic(i));
                    // set_orthographic(i, false);
                    Unity_set_fieldOfView_Orig(i, IPCamera::baseCamera.fov);
                }
                Unity_set_fieldOfView_Orig(self, IPCamera::baseCamera.fov);

                // Log::DebugFmt("main - get_orthographic: %d", get_orthographic(self));
                return IPCamera::baseCamera.fov;
            }
        }
        return Unity_get_fieldOfView_Orig(self);
    }

    UnityResolve::UnityType::Transform* cacheTrans = nullptr;
    UnityResolve::UnityType::Quaternion cacheRotation{};
    UnityResolve::UnityType::Vector3 cachePosition{};
    UnityResolve::UnityType::Vector3 cacheForward{};
    UnityResolve::UnityType::Vector3 cacheLookAt{};

    DEFINE_HOOK(void, Unity_set_rotation_Injected, (UnityResolve::UnityType::Transform* self, UnityResolve::UnityType::Quaternion* value)) {
        if (Config::enableFreeCamera) {
            static auto lookat_injected = reinterpret_cast<void (*)(void*self,
                                                                    UnityResolve::UnityType::Vector3* worldPosition, UnityResolve::UnityType::Vector3* worldUp)>(
                    Il2cppUtils::il2cpp_resolve_icall(
                            "UnityEngine.Transform::Internal_LookAt_Injected(UnityEngine.Vector3&,UnityEngine.Vector3&)"));
            static auto worldUp = UnityResolve::UnityType::Vector3(0, 1, 0);

            if (cameraTransformCache == self) {
                const auto cameraMode = IPCamera::GetCameraMode();
                if (cameraMode == IPCamera::CameraMode::FIRST_PERSON) {
                    if (cacheTrans && IsNativeObjectAlive(cacheTrans)) {
                        if (IPCamera::GetFirstPersonRoll() == IPCamera::FirstPersonRoll::ENABLE_ROLL) {
                            *value = cacheRotation;
                        }
                        else {
                            static HoshimiLocal::Misc::FixedSizeQueue<float> recordsY(60);
                            const auto newY = IPCamera::CheckNewY(cacheLookAt, true, recordsY);
                            UnityResolve::UnityType::Vector3 newCacheLookAt{cacheLookAt.x, newY, cacheLookAt.z};
                            lookat_injected(self, &newCacheLookAt, &worldUp);
                            return;
                        }
                    }
                }
                else if (cameraMode == IPCamera::CameraMode::FOLLOW) {
                    auto newLookAtPos = IPCamera::CalcFollowModeLookAt(cachePosition,
                                                                       IPCamera::followPosOffset, true);
                    lookat_injected(self, &newLookAtPos, &worldUp);
                    return;
                }
                else {
                    auto& origCameraLookat = IPCamera::baseCamera.lookAt;
                    lookat_injected(self, &origCameraLookat, &worldUp);
                    // Log::DebugFmt("fov: %f, target: %f", Unity_get_fieldOfView_Orig(mainCameraCache), IPCamera::baseCamera.fov);
                    return;
                }
            }
        }
        return Unity_set_rotation_Injected_Orig(self, value);
    }

    DEFINE_HOOK(void, Unity_set_position_Injected, (UnityResolve::UnityType::Transform* self, UnityResolve::UnityType::Vector3* data)) {
        if (Config::enableFreeCamera) {
            CheckAndUpdateMainCamera();

            if (cameraTransformCache == self) {
                const auto cameraMode = IPCamera::GetCameraMode();
                if (cameraMode == IPCamera::CameraMode::FIRST_PERSON) {
                    if (cacheTrans && IsNativeObjectAlive(cacheTrans)) {
                        *data = IPCamera::CalcFirstPersonPosition(cachePosition, cacheForward, IPCamera::firstPersonPosOffset);
                    }

                }
                else if (cameraMode == IPCamera::CameraMode::FOLLOW) {
                    auto newLookAtPos = IPCamera::CalcFollowModeLookAt(cachePosition, IPCamera::followPosOffset);
                    auto pos = IPCamera::CalcPositionFromLookAt(newLookAtPos, IPCamera::followPosOffset);
                    data->x = pos.x;
                    data->y = pos.y;
                    data->z = pos.z;
                }
                else {
                    //Log::DebugFmt("MainCamera set pos: %f, %f, %f", data->x, data->y, data->z);
                    auto& origCameraPos = IPCamera::baseCamera.pos;
                    data->x = origCameraPos.x;
                    data->y = origCameraPos.y;
                    data->z = origCameraPos.z;
                }
            }
        }

        return Unity_set_position_Injected_Orig(self, data);
    }

    struct SolisUniTask {
        void* source;
        int16_t token;
        int16_t padding0;
        int32_t padding1;
    };

    struct SolisCancellationToken {
        void* source;
    };

    static_assert(sizeof(SolisUniTask) == 16);
    static_assert(sizeof(SolisCancellationToken) == sizeof(void*));

    DEFINE_HOOK(SolisUniTask, InternalSetOrientationAsync,
                (void* self, int type, SolisCancellationToken cancellationToken, void* method)) {
        switch (Config::gameOrientation) {
        case 1: type = 0x2; break;  // FixedPortrait
        case 2: type = 0x3; break;  // FixedLandscape
        default: break;
        }
        return InternalSetOrientationAsync_Orig(self, type, cancellationToken, method);
    }

    // Solis.Title.TitlePresenter drives the title-screen button visibility. Missing methods only
    // log, so a game update cannot break the rest of the hooks.
    DEFINE_HOOK(SolisUniTask, TitlePresenter_Start, (void* self, void* method)) {
        const auto ret = TitlePresenter_Start_Orig(self, method);
        HoshimiLocal::Log::SetTitleScreenVisible(true);
        return ret;
    }

    DEFINE_HOOK(SolisUniTask, TitlePresenter_MoveOutGameAsync,
                (void* self, SolisCancellationToken cancellationToken, void* method)) {
        HoshimiLocal::Log::SetTitleScreenVisible(false);
        return TitlePresenter_MoveOutGameAsync_Orig(self, cancellationToken, method);
    }

    DEFINE_HOOK(void, TitlePresenter_OnDestroy, (void* self, void* method)) {
        HoshimiLocal::Log::SetTitleScreenVisible(false);
        TitlePresenter_OnDestroy_Orig(self, method);
    }

    // Solis.Common.Account.AccountManager.Migration.MigrateAsync is the game's migration call; its
    // onetimeToken argument is only present after a successful password login. Placed after the
    // SolisUniTask definition because the hook returns that type.
    DEFINE_HOOK(SolisUniTask, AccountManagerMigration_MigrateAsync,
                (Il2cppString* onetimeToken, void* ct, void* method)) {
        if (onetimeToken && !onetimeToken->ToString().empty()) {
            SavedLogin::ConsumePendingCredentials();
        }
        if (!AccountManagerMigration_MigrateAsync_Orig) return SolisUniTask{};
        return AccountManagerMigration_MigrateAsync_Orig(onetimeToken, ct, method);
    }

    // Runs the game's own Delete Data routine on the Unity main thread. Returns true only when
    // the method was resolved and the managed call returned without throwing.
    bool ClearUserDataOnce() {
        const auto klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common",
                                                 "SolisInitializer");
        if (!klass) {
            HoshimiLocal::Log::Error("ServerSwitch: SolisInitializer not found");
            return false;
        }
        const auto method = Il2cppUtils::il2cpp_class_get_method_from_name(
                klass->address, "ClearUserData", 1);
        if (!method || !method->methodPointer) {
            HoshimiLocal::Log::Error("ServerSwitch: SolisInitializer.ClearUserData not found");
            return false;
        }

        void* args[1] = { nullptr };  // ClearUserData(string migrationPublicUserId = null)
        void* exception = nullptr;
        UnityResolve::Invoke<void*>("il2cpp_runtime_invoke", method, nullptr, args, &exception);
        if (exception) {
            HoshimiLocal::Log::Error("ServerSwitch: SolisInitializer.ClearUserData threw");
            return false;
        }
        HoshimiLocal::Log::Info("ServerSwitch: SolisInitializer.ClearUserData -> ok");
        return true;
    }

    void UpdatePhoneSubtitleOverlay();
    void UpdateTalkHistoryTitleMarquees();
    bool SetObjectName(void* obj, const std::string& name);
    std::string GetObjectName(void* obj);

    DEFINE_HOOK(void, EndCameraRendering, (void* ctx, void* camera, void* method)) {
        EndCameraRendering_Orig(ctx, camera, method);
        UpdatePhoneSubtitleOverlay();
        UpdateTalkHistoryTitleMarquees();

        if (g_clearUserDataRequested.exchange(false)) {
            HoshimiLocal::Log::SetClearUserDataResult(ClearUserDataOnce());
        }
        ApplyPendingLinkFill();

        if (Config::enableFreeCamera && mainCameraCache) {
            Unity_set_fieldOfView_Orig(mainCameraCache, IPCamera::baseCamera.fov);
            if (IPCamera::GetCameraMode() == IPCamera::CameraMode::FIRST_PERSON) {
                mainCameraCache->SetNearClipPlane(0.001f);
            }
        }
    }

    DEFINE_HOOK(void, Unity_set_targetFrameRate, (int value)) {
        const auto configFps = Config::targetFrameRate;
        return Unity_set_targetFrameRate_Orig(configFps == 0 ? value: configFps);
    }

    // Asset names inside replacement model and costume chibi bundles: requested name -> container path in the bundle.
    // Holds only names that differ and whose latest load used a replacement bundle.
    namespace ModelReplaceNames {
        std::mutex mutex{};
        std::unordered_map<std::string, std::string> realNames{};
        // Assets whose body rename failed: the replacement cannot be used, so the original is
        // loaded for them for the rest of the process.
        std::unordered_set<std::string> failedRenames{};

        void Set(const std::string& requestedName, const std::string& realName) {
            std::lock_guard lock(mutex);
            if (requestedName == realName) realNames.erase(requestedName);
            else realNames.insert_or_assign(requestedName, realName);
        }

        void Remove(const std::string& requestedName) {
            std::lock_guard lock(mutex);
            realNames.erase(requestedName);
        }

        void AddFailedRename(const std::string& requestedName) {
            std::lock_guard lock(mutex);
            failedRenames.insert(requestedName);
        }

        bool IsRenameFailed(const std::string& requestedName) {
            std::lock_guard lock(mutex);
            return failedRenames.count(requestedName) > 0;
        }

        // Returns an empty string when the name is not replaced.
        std::string Find(const std::string& requestedName) {
            std::lock_guard lock(mutex);
            const auto iter = realNames.find(requestedName);
            return iter != realNames.end() ? iter->second : std::string();
        }
    }

    struct LoadHistoryEntry {
        std::string name;        // the name the game asked for
        std::string realName;    // the name given to Unity instead; empty when not replaced
        bool nullLogged = false; // the null-result error for this request was logged
    };
    std::unordered_map<void*, LoadHistoryEntry> loadHistory{};
    std::mutex loadHistoryMutex{};

    // The asset's own name without folders and extension: Unity reports container paths
    // ("assets/mdl_chr_x_body.prefab"), but the game compares plain names.
    std::string GetAssetStem(const std::string& path) {
        auto stem = path.substr(path.find_last_of('/') + 1);
        stem = stem.substr(0, stem.find_last_of('.'));
        return stem;
    }

    DEFINE_HOOK(void*, AssetBundle_LoadAssetAsync, (void* self, Il2cppString* name, void* type)) {
        if (!name) return AssetBundle_LoadAssetAsync_Orig(self, name, type);

        const auto nameStr = name->ToString();
        if (Config::debugImageResourceLog) {
            Log::DebugFmt("ResourceDebug[AssetBundle.LoadAssetAsync]: asset=%s", nameStr.c_str());
        }

        auto realName = ModelReplaceNames::Find(nameStr);
        Il2cppString* loadName = name;
        uint32_t loadNameHandle = 0;
        if (!realName.empty()) {
            if (const auto newName = Il2cppString::New(realName)) {
                loadName = newName;
                // Root the new string until Unity has read it.
                loadNameHandle = UnityResolve::Invoke<uint32_t>("il2cpp_gchandle_new", static_cast<void*>(newName), true);
                Log::InfoFmt("[ModelReplace] asset %s requested, loading %s", nameStr.c_str(), realName.c_str());
            } else {
                Log::ErrorFmt("[ModelReplace] asset %s: failed to allocate the name %s", nameStr.c_str(), realName.c_str());
                realName.clear();
            }
        }

        auto ret = AssetBundle_LoadAssetAsync_Orig(self, loadName, type);
        if (loadNameHandle) UnityResolve::Invoke<void>("il2cpp_gchandle_free", loadNameHandle);
        if (!ret && !realName.empty()) {
            Log::ErrorFmt("[ModelReplace] asset %s: LoadAssetAsync returned null for %s", nameStr.c_str(), realName.c_str());
        }
        // Overwrite: a finished request's address can be reused by a new one.
        if (ret) {
            const bool track = !realName.empty() || Config::debugImageResourceLog;
            std::lock_guard lock(loadHistoryMutex);
            if (track) loadHistory.insert_or_assign(ret, LoadHistoryEntry{nameStr, realName});
            else loadHistory.erase(ret);
        }
        return ret;
    }

    DEFINE_HOOK(void*, AssetBundleRequest_GetResult, (void* self)) {
        auto result = AssetBundleRequest_GetResult_Orig(self);
        std::string name, realName;
        bool hasEntry = false, logNull = false;
        {
            std::lock_guard lock(loadHistoryMutex);
            if (const auto iter = loadHistory.find(self); iter != loadHistory.end()) {
                auto& entry = iter->second;
                if (result) {
                    // The request produced a result: it is complete, copy and drop its entry now.
                    name = entry.name;
                    realName = entry.realName;
                    hasEntry = true;
                    loadHistory.erase(iter);
                } else if (!entry.nullLogged && !entry.realName.empty()) {
                    // The result is null while the request has not completed yet: log once per
                    // request and keep the entry so a later completed result is still handled.
                    entry.nullLogged = true;
                    name = entry.name;
                    realName = entry.realName;
                    logNull = true;
                }
            }
        }
        if (logNull) {
            Log::ErrorFmt("[ModelReplace] asset %s: loading %s returned null", name.c_str(), realName.c_str());
        }
        if (hasEntry) {
            // The game reads the character code from the body's object name, and story photos
            // are uploaded with that character. Give a body built for another outfit the
            // requested name, but only when its own plain name differs from the requested one.
            if (!realName.empty() && name.ends_with("_body")) {
                const auto realStem = GetAssetStem(realName);
                if (realStem != name && GetObjectName(result) == realStem) {
                    // The managed rename call runs without the lock held.
                    if (!SetObjectName(result, name)) {
                        // The replacement cannot be renamed, so it can no longer be used: keep
                        // the original for this body for the rest of the process.
                        Log::ErrorFmt("[ModelReplace] asset %s: failed to rename %s", name.c_str(), realName.c_str());
                        ModelReplaceNames::AddFailedRename(name);
                    }
                }
            }
            if (Config::debugImageResourceLog) {
                // The result is null when the bundle has no asset with the requested name.
                const auto assetClass = result ? Il2cppUtils::get_class_from_instance(result) : nullptr;
                const char* typeName = assetClass ? static_cast<Il2cppUtils::Il2CppClassHead*>(assetClass)->name : "<null>";
                Log::DebugFmt("ResourceDebug[AssetBundleRequest.GetResult]: asset=%s type=%s",
                              name.c_str(), typeName);
            }
        }
        return result;
    }

    DEFINE_HOOK(void*, Resources_Load, (Il2cppString* path, void* systemTypeInstance)) {
        auto ret = Resources_Load_Orig(path, systemTypeInstance);
        if (Config::debugImageResourceLog && path) {
            Log::DebugFmt("ResourceDebug[Resources.Load]: path=%s", path->ToString().c_str());
        }
        return ret;
    }

    DEFINE_HOOK(void, I18nHelper_SetUpI18n, (void* self, Il2cppString* lang, Il2cppString* localizationText, int keyComparison)) {
        std::string locTextStr = localizationText->ToString();
        Log::InfoFmt("SetUpI18n lang: %s, parsing %zu bytes of csv...", lang->ToString().c_str(), locTextStr.length());
        
        nlohmann::ordered_json fullDumpJson;
        
        std::stringstream ss(locTextStr);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty() || line.substr(0, 2) == "//") {
                continue;
            }
            size_t commaPos = line.find(',');
            if (commaPos != std::string::npos) {
                std::string key = line.substr(0, commaPos);
                std::string value = line.substr(commaPos + 1);
                fullDumpJson[key] = value;
            }
        }
        
        try {
            auto fullDumpPath = Local::GetBasePath() / "dump-files" / "localization.json";
            std::ofstream out(fullDumpPath);
            out << fullDumpJson.dump(4, 32, false);
            out.close();
            Log::InfoFmt("SetUpI18n full dump saved to %s", fullDumpPath.string().c_str());
        } catch (std::exception& e) {
            Log::ErrorFmt("Failed to save full dump: %s", e.what());
        }
        
        Log::InfoFmt("SetUpI18n CSV parsed and dumped.");
        I18nHelper_SetUpI18n_Orig(self, lang, localizationText, keyComparison);
    }

    DEFINE_HOOK(void, I18nHelper_SetValue, (void* self, Il2cppString* key, Il2cppString* value)) {
        // Log::InfoFmt("I18nHelper_SetValue: %s - %s", key->ToString().c_str(), value->ToString().c_str());
        std::string local;
        if (Local::GetI18n(key->ToString(), &local)) {
            I18nHelper_SetValue_Orig(self, key, UnityResolve::UnityType::String::New(local));
            return;
        }
        if (Config::textTest) {
            I18nHelper_SetValue_Orig(self, key, Il2cppString::New("[I18]" + value->ToString()));
        }
        else {
            I18nHelper_SetValue_Orig(self, key, value);
        }
    }

    void* koPatchedFontAsset = nullptr;
    void* runtimeKoreanFontAsset = nullptr;
    void* runtimeKoreanFontBundle = nullptr;
    std::chrono::steady_clock::time_point runtimeKoreanFontNextLoadAttempt{};
    bool fallbackRegistered = false;
    void* solisFontAsset = nullptr;
    void* sourceSansProAsset = nullptr;
    std::vector<void*> observedFontAssets{};

    void MarkReplacementAssetPersistent(void* obj);
    void InjectKoreanFallbackIntoObservedFonts(const char* source);
    void* GetKoreanFontAsset();

    std::string GetUnityObjectName(void* obj) {
        if (!obj) return "<null>";
        static auto get_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Object", "get_name");
        if (!get_name) return "<no get_name>";
        auto nameStr = get_name->Invoke<Il2cppString*>(obj);
        return nameStr ? nameStr->ToString() : "<null name>";
    }

    struct MaterialColor {
        float r;
        float g;
        float b;
        float a;
    };

    void CopyMaterialFloatProperty(void* srcMaterial, void* dstMaterial, const char* propName) {
        static auto HasProperty = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                         "UnityEngine", "Material", "HasProperty",
                                                         {"System.String"});
        static auto GetFloat = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Material", "GetFloat",
                                                      {"System.String"});
        static auto SetFloat = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Material", "SetFloat",
                                                      {"System.String", "System.Single"});
        if (!srcMaterial || !dstMaterial || !HasProperty || !GetFloat || !SetFloat) return;
        auto propStr = Il2cppString::New(propName);
        if (!HasProperty->Invoke<bool>(srcMaterial, propStr) ||
            !HasProperty->Invoke<bool>(dstMaterial, propStr)) {
            return;
        }
        SetFloat->Invoke<void>(dstMaterial, propStr, GetFloat->Invoke<float>(srcMaterial, propStr));
    }

    void CopyMaterialColorProperty(void* srcMaterial, void* dstMaterial, const char* propName) {
        static auto HasProperty = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                         "UnityEngine", "Material", "HasProperty",
                                                         {"System.String"});
        static auto GetColor = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Material", "GetColor",
                                                      {"System.String"});
        static auto SetColor = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Material", "SetColor",
                                                      {"System.String", "UnityEngine.Color"});
        if (!srcMaterial || !dstMaterial || !HasProperty || !GetColor || !SetColor) return;
        auto propStr = Il2cppString::New(propName);
        if (!HasProperty->Invoke<bool>(srcMaterial, propStr) ||
            !HasProperty->Invoke<bool>(dstMaterial, propStr)) {
            return;
        }
        SetColor->Invoke<void>(dstMaterial, propStr, GetColor->Invoke<MaterialColor>(srcMaterial, propStr));
    }

    void CopyRuntimeFontMaterialStyle(void* srcMaterial, void* dstMaterial) {
        if (!srcMaterial || !dstMaterial || srcMaterial == dstMaterial) return;

        // Keep atlas-bound properties on the runtime font material:
        // _MainTex, _TextureWidth, _TextureHeight, _GradientScale, _ScaleRatioA/B/C.
        const char* floatProps[] = {
                "_FaceDilate", "_OutlineWidth", "_OutlineSoftness",
                "_WeightNormal", "_WeightBold",
                "_Bevel", "_BevelOffset", "_BevelWidth", "_BevelClamp", "_BevelRoundness",
                "_LightAngle", "_SpecularPower", "_Reflectivity", "_Diffuse", "_Ambient",
                "_BumpOutline", "_BumpFace",
                "_GlowOffset", "_GlowInner", "_GlowOuter", "_GlowPower",
                "_UnderlayOffsetX", "_UnderlayOffsetY", "_UnderlayDilate", "_UnderlaySoftness",
                "_VertexOffsetX", "_VertexOffsetY",
                "_MaskSoftnessX", "_MaskSoftnessY",
                "_StencilComp", "_Stencil", "_StencilOp", "_StencilWriteMask", "_StencilReadMask", "_ColorMask"
        };
        for (const auto prop : floatProps) {
            CopyMaterialFloatProperty(srcMaterial, dstMaterial, prop);
        }

        const char* colorProps[] = {
                "_FaceColor", "_OutlineColor", "_SpecularColor", "_ReflectFaceColor",
                "_ReflectOutlineColor", "_GlowColor", "_UnderlayColor", "_ClipRect"
        };
        for (const auto prop : colorProps) {
            CopyMaterialColorProperty(srcMaterial, dstMaterial, prop);
        }

    }

    void ActivateKoreanFont() {
        if (Config::useRuntimeKoreanFont) return;
        if (koPatchedFontAsset) return;
        if (!sourceSansProAsset || !solisFontAsset) return;

        static auto set_isMultiAtlasTexturesEnabled = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                             "TMP_FontAsset", "set_isMultiAtlasTexturesEnabled");
        static auto ClearFontAssetData = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                "TMP_FontAsset", "ClearFontAssetData");
        static auto TryAddCharacters = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                              "TMP_FontAsset", "TryAddCharacters",
                                                              {"System.String", "System.Boolean"});

        // Solis-MK5 SDF의 FaceInfo 메트릭(pointSize/scale 등)을 SourceSansPro에 복사
        // → 한글 크기가 일본어와 동일해짐
        static int faceInfoOffset = -1;
        if (faceInfoOffset < 0) {
            static auto klass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_FontAsset");
            if (klass) {
                auto field = klass->Get<UnityResolve::Field>("m_FaceInfo");
                if (field) faceInfoOffset = field->offset;
            }
        }
        
        if (faceInfoOffset > 0) {
            // Preserve managed string references and copy only numeric FaceInfo metrics.
            constexpr int metricOffset = 0x18;
            constexpr int metricSize = 0x60 - metricOffset;
            auto* src = reinterpret_cast<char*>(solisFontAsset) + faceInfoOffset + metricOffset;
            auto* dst = reinterpret_cast<char*>(sourceSansProAsset) + faceInfoOffset + metricOffset;
            std::memcpy(dst, src, metricSize);
            Log::InfoFmt("[Font] Matched Korean font size to Solis via FaceInfo memcpy");
        }

        if (set_isMultiAtlasTexturesEnabled)
            set_isMultiAtlasTexturesEnabled->Invoke<void>(sourceSansProAsset, reinterpret_cast<void*>(1));
        if (ClearFontAssetData)
            ClearFontAssetData->Invoke<void>(sourceSansProAsset, reinterpret_cast<void*>(0));
        
        koPatchedFontAsset = sourceSansProAsset;
        fallbackRegistered = false;
        Log::InfoFmt("[Font] Korean font activation complete (SourceSansPro-Regular SDF)");
    }

    void* GetKoreanFontAsset() {
        if (Config::useRuntimeKoreanFont) {
            if (runtimeKoreanFontAsset && IsNativeObjectAlive(runtimeKoreanFontAsset)) {
                return runtimeKoreanFontAsset;
            }

            const auto now = std::chrono::steady_clock::now();
            if (now < runtimeKoreanFontNextLoadAttempt) return nullptr;
            runtimeKoreanFontNextLoadAttempt = now + std::chrono::seconds(5);

            const auto bundlePath = Local::GetBasePath() / "local-files" / "koreanfont";
            std::ifstream file(bundlePath, std::ios::binary);
            if (!file.is_open()) {
                Log::ErrorFmt("[Font] Runtime Korean font bundle not found: %s", bundlePath.string().c_str());
                return nullptr;
            }

            file.seekg(0, std::ios::end);
            const auto fileSize = file.tellg();
            if (fileSize <= 0) {
                Log::ErrorFmt("[Font] Runtime Korean font bundle is empty: %s", bundlePath.string().c_str());
                return nullptr;
            }
            file.seekg(0, std::ios::beg);

            std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
            file.read(reinterpret_cast<char*>(bytes.data()), fileSize);
            if (!file.good()) {
                Log::ErrorFmt("[Font] Failed to read runtime Korean font bundle: %s", bundlePath.string().c_str());
                return nullptr;
            }

            static auto byteKlass = Il2cppUtils::GetClass("mscorlib.dll", "System", "Byte");
            if (!byteKlass) return nullptr;
            auto il2cppBytes = UnityResolve::UnityType::Array<uint8_t>::New(byteKlass, bytes.size());
            std::memcpy(reinterpret_cast<void*>(il2cppBytes->GetData()), bytes.data(), bytes.size());

            using LoadFromMemoryInternal_t = void* (*)(void*, uint32_t);
            static auto LoadFromMemory_Internal = reinterpret_cast<LoadFromMemoryInternal_t>(
                    Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::LoadFromMemory_Internal(System.Byte[],System.UInt32)"));
            if (!LoadFromMemory_Internal) {
                LoadFromMemory_Internal = reinterpret_cast<LoadFromMemoryInternal_t>(
                        Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::LoadFromMemory_Internal(System.Byte[])"));
            }
            if (!LoadFromMemory_Internal) {
                Log::ErrorFmt("[Font] AssetBundle.LoadFromMemory_Internal icall not found");
                return nullptr;
            }

            runtimeKoreanFontBundle = LoadFromMemory_Internal(il2cppBytes, 0);
            if (!runtimeKoreanFontBundle) {
                Log::ErrorFmt("[Font] AssetBundle.LoadFromMemory_Internal returned null");
                return nullptr;
            }
            MarkReplacementAssetPersistent(runtimeKoreanFontBundle);

            using LoadAssetInternal_t = void* (*)(void*, void*, void*);
            static auto LoadAsset_Internal = reinterpret_cast<LoadAssetInternal_t>(
                    Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::LoadAsset_Internal(System.String,System.Type)"));
            if (!LoadAsset_Internal) {
                Log::ErrorFmt("[Font] AssetBundle.LoadAsset_Internal icall not found");
                return nullptr;
            }

            static auto tmpFontKlass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_FontAsset");
            static auto unityObjectKlass = Il2cppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Object");
            void* assetType = tmpFontKlass ? tmpFontKlass->GetType() : (unityObjectKlass ? unityObjectKlass->GetType() : nullptr);
            if (!assetType) {
                Log::ErrorFmt("[Font] TMP_FontAsset/Object System.Type not available");
                return nullptr;
            }

            const char* assetNames[] = {
                    "PretendardJP-SemiBold SDF",
                    "PretendardJP-SemiBold SDF.asset",
                    "PretendardJP-SemiBold",
                    "koreanfont"
            };
            for (const auto name : assetNames) {
                auto asset = LoadAsset_Internal(runtimeKoreanFontBundle, Il2cppString::New(name), assetType);
                if (!asset) continue;
                runtimeKoreanFontAsset = asset;
                MarkReplacementAssetPersistent(runtimeKoreanFontAsset);
                runtimeKoreanFontNextLoadAttempt = {};
                fallbackRegistered = false;
                Log::InfoFmt("[Font] Runtime Korean TMP_FontAsset loaded from bundle: %s", name);
                InjectKoreanFallbackIntoObservedFonts("RuntimeKoreanFontBundle.LoadAsset");
                return runtimeKoreanFontAsset;
            }

            Log::ErrorFmt("[Font] TMP_FontAsset was not found in runtime Korean font bundle");
            return nullptr;
        }

        if (koPatchedFontAsset && IsNativeObjectAlive(koPatchedFontAsset)) {
            return koPatchedFontAsset;
        }
        // Awake 훅이 아직 발동 안 된 경우: 로그 스팩 방지
        static bool warnedOnce = false;
        if (!warnedOnce) {
            warnedOnce = true;
            Log::ErrorFmt("[Font] Korean font asset not ready (SourceSansPro-Regular SDF not loaded yet)");
        }
        return nullptr;
    }

    bool ListContains(void* list, void* item) {
        if (!list || !item) return false;
        Il2cppUtils::Tools::CSListEditor<void*> editor(list);
        const auto count = editor.get_Count();
        if (count <= 0) return false;
        for (int i = 0; i < count; ++i) {
            if (editor.get_Item(i) == item) return true;
        }
        return false;
    }

    bool InsertFontAssetFallback(void* list, void* fontAsset, const char* target, bool first) {
        if (!list || !fontAsset) return false;
        if (ListContains(list, fontAsset)) return true;

        static auto List_Insert = Il2cppUtils::GetMethod("mscorlib.dll", "System.Collections.Generic", "List`1", "Insert");
        static auto List_Add = Il2cppUtils::GetMethod("mscorlib.dll", "System.Collections.Generic", "List`1", "Add");
        if (first && List_Insert) {
            List_Insert->Invoke<void>(list, 0, fontAsset);
        } else if (List_Add) {
            List_Add->Invoke<void>(list, fontAsset);
        } else if (List_Insert) {
            List_Insert->Invoke<void>(list, 0, fontAsset);
        } else {
            Log::ErrorFmt("[Font] List.Insert/Add not found for %s", target);
            return false;
        }

        return true;
    }

    bool InsertKoreanFontFirst(void* list, const char* target) {
        auto koFont = GetKoreanFontAsset();
        if (!list || !koFont) return false;
        return InsertFontAssetFallback(list, koFont, target, true);
    }

    void RegisterKoreanFontFallback() {
        if (fallbackRegistered) return;
        auto koFont = GetKoreanFontAsset();
        if (!koFont) return;

        static auto get_fallbackFontAssets = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                    "TMP_Settings", "get_fallbackFontAssets");
        if (!get_fallbackFontAssets) {
            Log::ErrorFmt("[Font] TMP_Settings.get_fallbackFontAssets not found!");
            return;
        }
        auto fallbackList = get_fallbackFontAssets->Invoke<void*>(nullptr);
        if (!fallbackList) {
            Log::ErrorFmt("[Font] TMP_Settings fallbackFontAssets list is null!");
            return;
        }
        if (InsertKoreanFontFirst(fallbackList, "TMP_Settings.fallbackFontAssets")) {
            fallbackRegistered = true;
            return;
        }
        static auto List_Add = Il2cppUtils::GetMethod("mscorlib.dll", "System.Collections.Generic",
                                                      "List`1", "Add");
        if (List_Add) {
            List_Add->Invoke<void>(fallbackList, koFont);
            fallbackRegistered = true;
            Log::InfoFmt("[Font] Korean font registered in TMP_Settings.fallbackFontAssets!");
        }
    }
 
    std::string ResolveJosa(std::string text) {
        if (text.empty()) return text;

        auto get_batchim = [](uint32_t code) -> int {
            if (code < 0xAC00 || code > 0xD7A3) return -1;
            return (code - 0xAC00) % 28;
        };

        auto get_special_batchim = [&text](size_t endPos) -> int {
            if (endPos == 0) return -1;

            const char lastByte = text[endPos - 1];
            if (lastByte >= '0' && lastByte <= '9') {
                static constexpr int digitBatchim[] = {
                        21, 8, 0, 16, 0, 0, 1, 8, 8, 0
                };
                return digitBatchim[lastByte - '0'];
            }

            size_t wordStart = endPos;
            while (wordStart > 0) {
                const char current = text[wordStart - 1];
                const bool isAsciiLetter = (current >= 'a' && current <= 'z') ||
                                           (current >= 'A' && current <= 'Z');
                if (!isAsciiLetter) break;
                wordStart--;
            }
            if (wordStart == endPos) return -1;

            std::string word = text.substr(wordStart, endPos - wordStart);
            std::transform(word.begin(), word.end(), word.begin(), [](unsigned char character) {
                if (character >= 'A' && character <= 'Z') return static_cast<char>(character + ('a' - 'A'));
                return static_cast<char>(character);
            });

            if (word == "fran") return 21; // 프랑
            if (word == "miho" || word == "kana") return 0; // 미호, 카나
            return -1;
        };

        size_t pos = 0;
        while ((pos = text.find("[", pos)) != std::string::npos) {
            size_t endPos = text.find("]", pos);
            if (endPos == std::string::npos) break;

            std::string tag = text.substr(pos, endPos - pos + 1);
            std::string replaceWith = "";
            
            // 앞 글자 유니코드 추출 (UTF-8 백트래킹)
            uint32_t lastChar = 0;
            if (pos > 0) {
                size_t prev = pos - 1;
                if ((text[prev] & 0x80) == 0) { // ASCII
                    lastChar = text[prev];
                } else { // Multi-byte
                    while (prev > 0 && (text[prev] & 0xC0) == 0x80) prev--;
                    // Simple UTF-8 to UTF-32 (3-byte Hangeul focus)
                    unsigned char c1 = text[prev];
                    if ((c1 & 0xF0) == 0xE0 && prev + 2 < pos) {
                        lastChar = ((c1 & 0x0F) << 12) | ((text[prev+1] & 0x3F) << 6) | (text[prev+2] & 0x3F);
                    }
                }
            }

            int batchim = get_special_batchim(pos);
            if (batchim < 0) batchim = get_batchim(lastChar);
            bool hasBatchim = (pos == 0) ? true : (batchim > 0);

            if (tag == "[은/는]") replaceWith = hasBatchim ? "\xEC\x9D\x80" : "\xEB\x8A\x94"; // 은 : 는
            else if (tag == "[이/가]") replaceWith = hasBatchim ? "\xEC\x9D\xB4" : "\xEA\xB0\x80"; // 이 : 가
            else if (tag == "[이/랑]" || tag == "[이랑/랑]") replaceWith = hasBatchim ? "\xEC\x9D\xB4\xEB\x9E\x91" : "\xEB\x9E\x91"; // 이랑 : 랑
            else if (tag == "[이/라]" || tag == "[이라/라]") replaceWith = hasBatchim ? "\xEC\x9D\xB4\xEB\x9D\xBC" : "\xEB\x9D\xBC"; // 이라 : 라
            else if (tag == "[이/다]" || tag == "[이다/다]") replaceWith = hasBatchim ? "\xEC\x9D\xB4\xEB\x8B\xA4" : "\xEB\x8B\xA4"; // 이다 : 다
            else if (tag == "[와/과]" || tag == "[과/와]") replaceWith = hasBatchim ? "\xEA\xB3\xBC" : "\xEC\x99\x80"; // 과 : 와
            else if (tag == "[을/를]") replaceWith = hasBatchim ? "\xEC\x9D\x84" : "\xEB\xA5\xBC"; // 을 : 를
            else if (tag == "[아/야]") replaceWith = hasBatchim ? "\xEC\x95\x84" : "\xEC\x95\xBC"; // 아 : 야
            else if (tag == "[으/로]" || tag == "[으로/로]") {
                // ㄹ 받침(8)인 경우 '로' 선택
                if (batchim == 8) replaceWith = "\xEB\xA1\x9C"; // 로
                else replaceWith = hasBatchim ? "\xEC\x9C\xBC\xEB\xA1\x9C" : "\xEB\xA1\x9C"; // 으로 : 로
            }

            if (!replaceWith.empty()) {
                text.replace(pos, tag.length(), replaceWith);
                pos += replaceWith.length();
            } else {
                pos = endPos + 1;
            }
        }
        return text;
    }

    std::string FixLigature(std::string text) {
        if (text.empty()) return text;
        size_t pos = 0;
        
        // 쉼표가 인게임에서 잘 보이는 하단작은따옴표로 치환해서 보여주게
        // 단, 텍스트가 숫자로만 이루어져 있는 경우는 제외
        bool isOnlyNumbers = true;
        for (char c : text) {
            if (!(c >= '0' && c <= '9') && 
                c != ',' && c != '.' && c != ' ' && c != '+' && c != '-' && c != '%' && c != 'x' && c != 'X' && c != '/') {
                isOnlyNumbers = false;
                break;
            }
        }

        // 쉼표 치환은 한국어 텍스트일 때만 적용 (영문 텍스트의 쉼표를 보존)
        bool hasHangul = false;
        for (size_t i = 0; i < text.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            if (c >= 0xEA && c <= 0xED) { hasHangul = true; break; }
        }

        if (!isOnlyNumbers && hasHangul) {
            while ((pos = text.find(",", pos)) != std::string::npos) {
                text.replace(pos, 1, "\xE2\x80\x9A");
                pos += 3;
            }
        }
        pos = 0;

        // 스토리창 범인: U+2E3A (Two-Em Dash, \xE2\xB8\xBA) 를 Em Dash(—) 하나로 치환
        while ((pos = text.find("\xE2\xB8\xBA", pos)) != std::string::npos) {
            text.replace(pos, 3, "\xE2\x80\x94");
            pos += 3;
        }

        // 사용자 닉네임을 먼저 치환해 받침 기준으로 조사를 선택
        text = Config::ReplaceDisplayUserName(std::move(text));

        // 한국어 조사 처리 추가
        text = ResolveJosa(text);

        return text;
    }

    DEFINE_HOOK(Il2cppString*, ADVEnginePresenterBase_get_UserName, (void* self, void* mtd)) {
        auto originalName = ADVEnginePresenterBase_get_UserName_Orig(self, mtd);
        if (Config::displayUserName.empty()) return originalName;
        return Il2cppString::New(Config::displayUserName);
    }

    DEFINE_HOOK(Il2cppString*, MessageDetail_GetReplacedMessage,
                (void* self, Il2cppString* userName, void* mtd)) {
        if (!Config::displayUserName.empty()) {
            userName = Il2cppString::New(Config::displayUserName);
        }
        return MessageDetail_GetReplacedMessage_Orig(self, userName, mtd);
    }

    DEFINE_HOOK(Il2cppString*, MessageDetail_GetNotificationText,
                (void* self, Il2cppString* userName, void* mtd)) {
        if (!Config::displayUserName.empty()) {
            userName = Il2cppString::New(Config::displayUserName);
        }
        return MessageDetail_GetNotificationText_Orig(self, userName, mtd);
    }

    std::unordered_set<void*> updatedFontPtrs{};
    std::unordered_set<void*> forcedTextPtrs{};
    std::unordered_set<void*> runtimeFallbackOriginalFontPtrs{};

    void TrackObservedFontAsset(void* fontAsset) {
        if (!fontAsset) return;
        if (std::find(observedFontAssets.begin(), observedFontAssets.end(), fontAsset) != observedFontAssets.end()) return;
        if (observedFontAssets.size() > 512) observedFontAssets.erase(observedFontAssets.begin());
        observedFontAssets.emplace_back(fontAsset);
    }

    void InjectKoreanFallbackIntoFontAsset(void* fontAsset, const char* source) {
        if (!Config::replaceFont || !fontAsset) return;
        auto koFont = GetKoreanFontAsset();
        if (!koFont || fontAsset == koFont) return;

        static auto get_fallbackFontAssetTable = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                        "TMP_FontAsset", "get_fallbackFontAssetTable");
        static auto set_fallbackFontAssetTable = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                        "TMP_FontAsset", "set_fallbackFontAssetTable");
        if (!get_fallbackFontAssetTable || !set_fallbackFontAssetTable) return;

        auto fallbackTable = get_fallbackFontAssetTable->Invoke<void*>(fontAsset);
        if (!fallbackTable) {
            static auto List_klass = Il2cppUtils::GetClass("mscorlib.dll", "System.Collections.Generic", "List`1");
            static auto List_ctor = Il2cppUtils::GetMethod("mscorlib.dll", "System.Collections.Generic", "List`1", ".ctor");
            if (!List_klass || !List_ctor) return;
            fallbackTable = List_klass->New<void*>();
            List_ctor->Invoke<void>(fallbackTable);
            set_fallbackFontAssetTable->Invoke<void>(fontAsset, fallbackTable);
        }

        if (InsertKoreanFontFirst(fallbackTable, source)) {
            updatedFontPtrs.emplace(fontAsset);
        }
    }

    void InjectKoreanFallbackIntoObservedFonts(const char* source) {
        for (auto fontAsset : observedFontAssets) {
            if (!fontAsset || !IsNativeObjectAlive(fontAsset)) continue;
            InjectKoreanFallbackIntoFontAsset(fontAsset, source);
        }
    }

    void AddOriginalFontFallbackToRuntimeFont(void* originalFontAsset, const char* source) {
        auto koFont = GetKoreanFontAsset();
        if (!Config::replaceFont || !Config::useRuntimeKoreanFont ||
            !koFont || !originalFontAsset || originalFontAsset == koFont) {
            return;
        }
        if (runtimeFallbackOriginalFontPtrs.contains(originalFontAsset)) return;
        if (runtimeFallbackOriginalFontPtrs.size() > 512) runtimeFallbackOriginalFontPtrs.clear();

        static auto get_fallbackFontAssetTable = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                        "TMP_FontAsset", "get_fallbackFontAssetTable");
        static auto set_fallbackFontAssetTable = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                        "TMP_FontAsset", "set_fallbackFontAssetTable");
        if (!get_fallbackFontAssetTable || !set_fallbackFontAssetTable) return;

        auto fallbackTable = get_fallbackFontAssetTable->Invoke<void*>(koFont);
        if (!fallbackTable) {
            static auto List_klass = Il2cppUtils::GetClass("mscorlib.dll", "System.Collections.Generic", "List`1");
            static auto List_ctor = Il2cppUtils::GetMethod("mscorlib.dll", "System.Collections.Generic", "List`1", ".ctor");
            if (!List_klass || !List_ctor) return;
            fallbackTable = List_klass->New<void*>();
            List_ctor->Invoke<void>(fallbackTable);
            set_fallbackFontAssetTable->Invoke<void>(koFont, fallbackTable);
        }

        if (InsertFontAssetFallback(fallbackTable, originalFontAsset, source, false)) {
            runtimeFallbackOriginalFontPtrs.emplace(originalFontAsset);
        }
    }

    void UpdateFont(void* TMP_Textself) {
        if (!Config::replaceFont) return;

        // 전역 폴백 등록 (koPatchedFontAsset 이 준비됐을 때만 실행)
        RegisterKoreanFontFallback();

        static auto get_font = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                      "TMPro", "TMP_Text", "get_font");
        static auto set_font = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                      "TMPro", "TMP_Text", "set_font");
        static auto get_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Object", "get_name");
        static auto SetAllDirty = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                         "TMPro", "TMP_Text", "SetAllDirty");
        static auto SetVerticesDirty = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                              "TMPro", "TMP_Text", "SetVerticesDirty");
        static auto SetMaterialDirty = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                              "TMPro", "TMP_Text", "SetMaterialDirty");
        static auto get_fontMaterial = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                              "TMPro", "TMP_Text", "get_fontMaterial");
        static auto get_fontSharedMaterial = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll",
                                                                    "TMPro", "TMP_Text", "get_fontSharedMaterial");

        auto fontAsset = get_font->Invoke<void*>(TMP_Textself);
        if (!fontAsset) return;
        TrackObservedFontAsset(fontAsset);
        if (updatedFontPtrs.size() > 200) updatedFontPtrs.clear();
        if (forcedTextPtrs.size() > 1000) forcedTextPtrs.clear();

        auto koFont = GetKoreanFontAsset();
        if (!koFont) return;

        if (fontAsset != koFont && !updatedFontPtrs.contains(fontAsset)) {
            InjectKoreanFallbackIntoFontAsset(fontAsset, "TMP_Text.font.fallbackFontAssetTable");
        }
        if (fontAsset == koFont) {
            if (Config::useRuntimeKoreanFont) {
                if (SetAllDirty) {
                    SetAllDirty->Invoke<void>(TMP_Textself);
                } else {
                    if (SetVerticesDirty) SetVerticesDirty->Invoke<void>(TMP_Textself);
                    if (SetMaterialDirty) SetMaterialDirty->Invoke<void>(TMP_Textself);
                }
            }
            return;
        }

        if (Config::useRuntimeKoreanFont && set_font) {
            AddOriginalFontFallbackToRuntimeFont(fontAsset, "RuntimeKoreanFont.fallbackFontAssetTable");

            void* originalMaterial = nullptr;
            if (get_fontMaterial) {
                originalMaterial = get_fontMaterial->Invoke<void*>(TMP_Textself);
            }
            if (!originalMaterial && get_fontSharedMaterial) {
                originalMaterial = get_fontSharedMaterial->Invoke<void*>(TMP_Textself);
            }

            set_font->Invoke<void>(TMP_Textself, koFont);

            void* runtimeMaterial = nullptr;
            if (get_fontMaterial) {
                runtimeMaterial = get_fontMaterial->Invoke<void*>(TMP_Textself);
            }
            if (!runtimeMaterial && get_fontSharedMaterial) {
                runtimeMaterial = get_fontSharedMaterial->Invoke<void*>(TMP_Textself);
            }
            CopyRuntimeFontMaterialStyle(originalMaterial, runtimeMaterial);

            if (SetAllDirty) {
                SetAllDirty->Invoke<void>(TMP_Textself);
            } else {
                if (SetVerticesDirty) SetVerticesDirty->Invoke<void>(TMP_Textself);
                if (SetMaterialDirty) SetMaterialDirty->Invoke<void>(TMP_Textself);
            }

            if (!forcedTextPtrs.contains(TMP_Textself)) {
                forcedTextPtrs.emplace(TMP_Textself);
            }
        }
    }


    std::string currentPhoneSubtitleText{};
    void* phoneSubtitleTimerOwner = nullptr;
    void ClearPhoneSubtitle();
    void SetPhoneCallLayoutShift(void* timerComponent, bool shifted);

    struct ActivePhoneSubtitleState {
        bool active = false;
        void* source = nullptr;
        std::string clipName{};
        float startTime = 0.0f;
        float clipLength = 0.0f;
        int currentIndex = -1;
    } activePhoneSubtitle{};

    std::string GetUnityTransformPath(void* transform, int maxDepth = 12) {
        if (!transform) return "<no transform>";

        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        std::vector<std::string> names;
        void* current = transform;
        for (int depth = 0; current && IsNativeObjectAlive(current) && depth < maxDepth; ++depth) {
            names.emplace_back(GetUnityObjectName(current));
            if (!get_parent) break;
            current = get_parent->Invoke<void*>(current);
        }

        std::string path;
        for (auto it = names.rbegin(); it != names.rend(); ++it) {
            if (!path.empty()) path += "/";
            path += *it;
        }
        return path.empty() ? "<empty path>" : path;
    }

    std::string GetUnityComponentPath(void* component) {
        if (!component) return "<null component>";
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        if (!get_transform) return GetUnityObjectName(component);
        auto transform = get_transform->Invoke<void*>(component);
        return GetUnityTransformPath(transform) + " [component=" + GetUnityObjectName(component) + "]";
    }

    // ---- Live HUD geometry fixes: beats-label overlap, tiny Settings button, tiny live-effect text ----
    static bool ReadRectTransformVec2(void* component, bool size, ImageDebugVector2* out) {
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        if (!get_transform || !component || !out) return false;
        static auto getAP = reinterpret_cast<void(*)(void*, ImageDebugVector2*, void*)>(
            Il2cppUtils::GetMethodPointer("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchoredPosition_Injected", {"UnityEngine.Vector2&"}));
        static auto getSD = reinterpret_cast<void(*)(void*, ImageDebugVector2*, void*)>(
            Il2cppUtils::GetMethodPointer("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_sizeDelta_Injected", {"UnityEngine.Vector2&"}));
        auto fn = size ? getSD : getAP;
        if (!fn) return false;
        void* tr = get_transform->Invoke<void*>(component);
        if (!tr) return false;
        fn(tr, out, nullptr);
        return true;
    }

    void TryApplyLiveHudGeometry(void* self, const std::string& text) {
        if (!self || !IsNativeObjectAlive(self)) return;

        // Classify by the CURRENT path on every call. Unity pools/reuses components,
        // so caching the classification by raw pointer makes unrelated labels that
        // reuse a freed pointer inherit a stale kind (this previously forced the
        // live-effect font onto home-footer buttons like "Shop"/"Management").
        auto klass = Il2cppUtils::get_class_from_instance(self);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return;
        const std::string path = GetUnityComponentPath(self);
        int kind = 0;
        if (path.find("LiveBeatCount/BeatCountHead") != std::string::npos) kind = 1;
        else if (path.find("OpenSettingButton/Label") != std::string::npos) kind = 2;
        else if (path.find("SkillCardCutEffectView") != std::string::npos ||
                 path.find("LiveLogListCellEffectRow") != std::string::npos) kind = 3;
        else if (path.find("CardBasicInfo/Container/Info/Layout/Level/Layout/Lv") != std::string::npos) kind = 4;
        else if (text == "Rank" && path.find("LeagueTab/") != std::string::npos &&
                 path.find("ResultPanel/RankRoot/RankUnit") != std::string::npos) kind = 5;
        if (kind == 0) return;

        // Never re-enter while invoking TMP/RectTransform setters: setting font
        // size / rect size can trigger further text or layout updates, which
        // previously deadlocked the game.
        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});

        if (kind == 1) {
            // Issue 3: shift the "Beats Left" label left so the countdown no longer overlaps it.
            static std::unordered_set<void*> applied;
            if (applied.insert(self).second) {
                ImageDebugVector2 cur{};
                if (ReadRectTransformVec2(self, false, &cur) && get_transform && set_anchoredPosition) {
                    void* tr = get_transform->Invoke<void*>(self);
                    if (tr) set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(cur.x - 70.0f, cur.y));
                }
            }
        } else if (kind == 2) {
            // Issue 4: widen the tiny in-live "Settings" label box so TMP autosize keeps it readable.
            static std::unordered_set<void*> applied;
            if (applied.insert(self).second && get_transform && set_sizeDelta) {
                ImageDebugVector2 sz{};
                if (ReadRectTransformVec2(self, true, &sz)) {
                    void* tr = get_transform->Invoke<void*>(self);
                    if (tr) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(200.0f, sz.y));
                }
            }
        } else if (kind == 3) {
            // kind == 3 (issue 5): let the long ability-effect captions use more
            // horizontal space. Widen the caption box (re-applied if the game
            // resets it) so TMP's own sizing can keep the font readable, without
            // forcing font sizes (which fought the game's per-frame re-sizing).
            if (get_transform && set_sizeDelta) {
                ImageDebugVector2 sz{};
                if (ReadRectTransformVec2(self, true, &sz) && sz.x > 0.0f && sz.x < 660.0f) {
                    void* tr = get_transform->Invoke<void*>(self);
                    if (tr) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(660.0f, sz.y));
                }
            }
        } else if (kind == 4) {
            // Card view: the English card name is longer than the JP original and
            // wraps to two lines, overlapping the "Lv N /max" indicator above it.
            // Move the whole level indicator up (once) so it clears the name.
            static std::unordered_set<void*> levelMoved;
            static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
            if (levelMoved.insert(self).second && get_transform && get_parent && set_anchoredPosition) {
                void* tr = get_transform->Invoke<void*>(self);                    // .../Level/Layout/Lv
                void* layoutTr = tr ? get_parent->Invoke<void*>(tr) : nullptr;    // .../Level/Layout
                void* levelTr = layoutTr ? get_parent->Invoke<void*>(layoutTr) : nullptr; // .../Level
                if (levelTr) {
                    ImageDebugVector2 cur{};
                    if (ReadRectTransformVec2(levelTr, false, &cur)) {
                        set_anchoredPosition->Invoke<void>(levelTr, UnityResolve::UnityType::Vector2(cur.x, cur.y + 50.0f));
                        Log::InfoFmt("[CardLevel] moved level up 50 (was y=%.1f)", cur.y);
                    }
                }
            }
        } else if (kind == 5) {
            // VENUS League news result card: the rank unit box is sized for the JP
            // "位" (32 wide), so "Rank" overflows it and the rank-change triangle,
            // laid out right after the box, lands on top of the word. Widen the box
            // so the triangle sits past it (re-applied if the game resets it).
            if (get_transform && set_sizeDelta) {
                ImageDebugVector2 sz{};
                if (ReadRectTransformVec2(self, true, &sz) && sz.x > 0.0f && sz.x < 80.0f) {
                    void* tr = get_transform->Invoke<void*>(self);
                    if (tr) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(80.0f, sz.y));
                }
            }
        }

        busy = false;
    }

    // Orientation selector on the story-player pre-load screen ("TAP TO START").
    // The JP labels 縦画面 / 横画面 are 3 chars and fit the fixed-width radio
    // labels, but the EN "Vertical" / "Horizontal" are far longer and wrap
    // mid-word ("Verti/cal", "Horiz/ontal"). Force a single line and let TMP
    // autosize shrink the font to fit the box width.
    void FitOrientationSelectorLabel(void* textComponent, const std::string& text) {
        if (!textComponent) return;
        if (text != "縦画面" && text != "横画面" && text != "Vertical" && text != "Horizontal") return;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!set_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax || !get_fontSize) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        float design = get_fontSize->Invoke<float>(textComponent);
        if (design > 0.0f) {
            if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, false);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.3f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }
        static std::unordered_set<void*> logged;
        if (logged.insert(textComponent).second) {
            Log::InfoFmt("[OrientLabel] path=%s text=%.16s design=%.2f",
                         GetUnityComponentPath(textComponent).c_str(), text.c_str(), design);
        }
        busy = false;
    }

    // Issue #13: the Call History sheet title ("Call History with {name}") is far
    // longer than the JP title and wraps onto a second line that spills out of the
    // header panel and over the subtitle. Keep it on one line and let TMP autosize
    // shrink the font to fit the header width.
    void FitCallHistorySheetTitle(void* textComponent, const std::string& text) {
        if (!textComponent) return;
        static const std::string kPrefix = "Call History with ";
        if (text.compare(0, kPrefix.size(), kPrefix) != 0) return;
        // Only TMP labels: ProbeTextComponent is also reached from uGUI Text and
        // input-field setters, which must not receive TMP_Text calls.
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!set_enableAutoSizing || !get_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax || !get_fontSize) return;

        // Already autosizing: applied on an earlier set_text. Skipping keeps the max
        // at the design size (get_fontSize returns the shrunk size once autosize runs).
        if (get_enableAutoSizing->Invoke<bool>(textComponent)) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        const float design = get_fontSize->Invoke<float>(textComponent);
        if (design > 0.0f) {
            if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, false);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.3f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
            static int logCount = 0;
            if (logCount < 3) {
                ++logCount;
                Log::InfoFmt("[CallHistoryTitle] class=%s path=%s design=%.2f", klass->name,
                             GetUnityComponentPath(textComponent).c_str(), design);
            }
        }
        busy = false;
    }

    // Issue #19: Office stat card footer label ("Current" / "This month") is a 46-wide centred box sized for 現在; the EN text spills off both sides of the card. Left-align it, widen it rightward towards the value (left edge kept), and let TMP autosize shrink it if still too long. Autosize being on marks it as already applied (get_fontSize returns the shrunk size afterwards).
    void FitOfficePointLabel(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        if (GetUnityObjectName(textComponent) != "Label") return;
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("/CompanyTopButton/Point/Label") == std::string::npos) return;

        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        if (!get_enableAutoSizing) return;
        // Already autosizing: applied on an earlier set_text (get_fontSize returns the shrunk size once autosize runs).
        if (get_enableAutoSizing->Invoke<bool>(textComponent)) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        constexpr float kOfficePointLabelWidth = 116.0f;

        ImageDebugVector2 sd{};
        if (!ReadRectTransformVec2(textComponent, true, &sd)) { busy = false; return; }
        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(textComponent, false, &ap)) { busy = false; return; }

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!get_transform || !get_pivot || !set_sizeDelta || !set_anchoredPosition ||
            !set_enableWordWrapping || !set_alignment || !set_fontSizeMax || !set_fontSizeMin || !set_enableAutoSizing || !get_fontSize) {
            busy = false;
            return;
        }

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) { busy = false; return; }
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr);

        const float design = get_fontSize->Invoke<float>(textComponent);
        if (design <= 0.0f) { busy = false; return; }

        const float delta = kOfficePointLabelWidth - sd.x;
        set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(kOfficePointLabelWidth, sd.y));
        set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x + delta * pivot.x, ap.y));

        set_enableWordWrapping->Invoke<void>(textComponent, false);
        set_alignment->Invoke<void>(textComponent, 4097);
        set_fontSizeMax->Invoke<void>(textComponent, design);
        set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
        set_enableAutoSizing->Invoke<void>(textComponent, true);
        static int logCount = 0;
        if (logCount < 3) {
            ++logCount;
            Log::InfoFmt("[OfficePointLabel] path=%s w=%.1f->%.1f pivot=%.2f design=%.2f",
                         path.c_str(), sd.x, kOfficePointLabelWidth, pivot.x, design);
        }
        busy = false;
    }

    // Issue #21: Activity page card titles. "Base Salary" is a 120-wide left-aligned box sized for the JP text, so the EN text runs right off-centre from the coin icon; "Total<br>Schedule Time" is a 200-wide box on a 302-wide card and "Schedule Time" spills past both card edges. Widen each title about its current centre and centre-align it; the narrow WorkTotal title also autosizes. Width already at the target marks it as applied.
    void FitSalaryActivityTitle(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        if (GetUnityObjectName(textComponent) != "Title") return;
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("SalaryActivityListCell") == std::string::npos) return;
        const bool isBaseSalary = path.find("/BaseSalary/Panel/Title") != std::string::npos;
        const bool isWorkTotal = path.find("/WorkTotal/Panel/Title") != std::string::npos;
        if (!isBaseSalary && !isWorkTotal) return;

        const float targetWidth = isBaseSalary ? 300.0f : 260.0f;

        ImageDebugVector2 sd{};
        if (!ReadRectTransformVec2(textComponent, true, &sd)) return;
        if (sd.x >= targetWidth - 0.5f) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(textComponent, false, &ap)) { busy = false; return; }

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!get_transform || !get_pivot || !set_sizeDelta || !set_anchoredPosition ||
            !set_enableWordWrapping || !set_alignment || !set_fontSizeMax || !set_fontSizeMin || !set_enableAutoSizing || !get_fontSize) {
            busy = false;
            return;
        }

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) { busy = false; return; }
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr);

        const float design = get_fontSize->Invoke<float>(textComponent);
        if (design <= 0.0f) { busy = false; return; }

        const float centre = ap.x + sd.x * (0.5f - pivot.x);
        set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sd.y));
        set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(centre - targetWidth * (0.5f - pivot.x), ap.y));

        set_enableWordWrapping->Invoke<void>(textComponent, false);
        set_alignment->Invoke<void>(textComponent, 4098);
        if (isWorkTotal) {
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }
        static int logCount = 0;
        if (logCount < 4) {
            ++logCount;
            Log::InfoFmt("[SalaryActivityTitle] path=%s w=%.1f->%.1f centre=%.1f pivot=%.2f design=%.2f",
                         path.c_str(), sd.x, targetWidth, centre, pivot.x, design);
        }
        busy = false;
    }

    // Issue #20: the Interact Lv screen's three English labels overflow their
    // boxes. Header title "LevelLabel" is a 134-wide centred box with
    // characterSpacing 30 sized for JP; character-card name " Name" sits under
    // the card's top-right corner icon in a 40-tall right-anchored one-line box,
    // so it gets a taller box below the icon, centred between the portrait and
    // the right edge; card "EnjoyLevelText" is a 73-wide left-aligned
    // box. Also covers the Performance screen badge (shares CompanyLevelView/
    // GaugeRoot/InfoView), including its "PointLabel". The badge guard checks
    // style, not just width, because the game resets characterSpacing and
    // autosize between passes, leaving a width-only guard unable to re-apply.
    void FitCompanyEnjoyLabels(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        const std::string objName = GetUnityObjectName(textComponent);
        const bool isHeader = objName == "LevelLabel";
        const bool isCardName = objName == " Name";
        const bool isCardLevel = objName == "EnjoyLevelText";
        const bool isPointLabel = objName == "PointLabel";
        const bool isMissionTitle = objName == "Title";
        if (!isHeader && !isCardName && !isCardLevel && !isPointLabel && !isMissionTitle) return;
        const std::string path = GetUnityComponentPath(textComponent);
        if (isHeader) {
            if (path.find("CompanyLevelView/GaugeRoot/InfoView/LevelLabel") == std::string::npos) return;
        } else if (isMissionTitle) {
            // Performance task card title: long EN titles run over the card's
            // right-side tower icon; shrink the box to the text area.
            if (path.find("CompanyTrustMissionListCell") == std::string::npos) return;
            if (path.find("/Button/Title [component=Title]") == std::string::npos) return;
        } else if (isPointLabel) {
            if (path.find("CompanyLevelView/GaugeRoot/InfoView/PointLabel") == std::string::npos) return;
        } else {
            if (path.find("CompanyEnjoyCharacterListCell") == std::string::npos) return;
            if (isCardName && path.find("/CharacterCell/ Name") == std::string::npos) return;
            if (isCardLevel && path.find("/GaugeBack/EnjoyLevelText") == std::string::npos) return;
        }

        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        if (!get_enableAutoSizing) return;
        // Already autosizing → skip card targets (applied on an earlier set_text).
        // Badge targets (header, point label) must re-apply even when autosizing is
        // on, because the game can reset characterSpacing / autosize between passes.
        // The mission-title target keeps its height guard instead: the prefab ships
        // with autosize already on, so that flag cannot signal "already applied".
        if (!isHeader && !isPointLabel && !isMissionTitle) {
            if (get_enableAutoSizing->Invoke<bool>(textComponent)) return;
        }

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_characterSpacing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_characterSpacing", {"System.Single"});
        static auto get_characterSpacing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_characterSpacing");
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto set_lineSpacing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_lineSpacing", {"System.Single"});
        if (!get_transform || !get_pivot || !set_sizeDelta || !set_anchoredPosition ||
            !set_enableWordWrapping || !set_alignment || !set_fontSizeMax || !set_fontSizeMin || !set_enableAutoSizing ||
            !set_characterSpacing || !get_characterSpacing || !get_fontSize || !set_lineSpacing) {
            busy = false;
            return;
        }

        ImageDebugVector2 sd{};
        if (!ReadRectTransformVec2(textComponent, true, &sd)) { busy = false; return; }
        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(textComponent, false, &ap)) { busy = false; return; }

        // Already applied: three-part style guard for badge targets (width + autosize + spacing),
        // width/sizeDelta guards for card targets.
        if (isHeader && sd.x >= 239.5f && get_enableAutoSizing->Invoke<bool>(textComponent) && get_characterSpacing->Invoke<float>(textComponent) <= 0.5f) { busy = false; return; }
        if (isPointLabel && sd.x >= 259.5f && get_enableAutoSizing->Invoke<bool>(textComponent) && get_characterSpacing->Invoke<float>(textComponent) <= 0.5f) { busy = false; return; }
        if (isCardName && sd.y >= 89.5f) { busy = false; return; }
        if (isCardLevel && sd.x >= 119.5f) { busy = false; return; }
        if (isMissionTitle && sd.y >= 89.5f) { busy = false; return; }

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) { busy = false; return; }
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr);

        const float rawDesign = get_fontSize->Invoke<float>(textComponent);
        // Cached design font size for badge targets: autosize shrinks the font,
        // so re-reads after the first application see a smaller value.
        static float cachedHeaderDesign = 0.0f;
        static float cachedPointDesign = 0.0f;
        static float cachedMissionDesign = 0.0f;
        float design = rawDesign;
        if (isHeader) {
            if (cachedHeaderDesign <= 0.0f && rawDesign > 0.0f) cachedHeaderDesign = rawDesign;
            design = cachedHeaderDesign;
        } else if (isPointLabel) {
            if (cachedPointDesign <= 0.0f && rawDesign > 0.0f) cachedPointDesign = rawDesign;
            design = cachedPointDesign;
        } else if (isMissionTitle) {
            if (cachedMissionDesign <= 0.0f && rawDesign > 0.0f) cachedMissionDesign = rawDesign;
            design = cachedMissionDesign;
        }
        if (design <= 0.0f) { busy = false; return; }

        if (isHeader) {
            const float targetWidth = 240.0f;
            const float centre = ap.x + sd.x * (0.5f - pivot.x);
            set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sd.y));
            set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(centre - targetWidth * (0.5f - pivot.x), ap.y));
            set_characterSpacing->Invoke<void>(textComponent, 0.0f);
            set_enableWordWrapping->Invoke<void>(textComponent, false);
            set_alignment->Invoke<void>(textComponent, 4098);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, 14.0f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        } else if (isPointLabel) {
            const float targetWidth = 260.0f;
            const float centre = ap.x + sd.x * (0.5f - pivot.x);
            set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sd.y));
            set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(centre - targetWidth * (0.5f - pivot.x), ap.y));
            set_characterSpacing->Invoke<void>(textComponent, 0.0f);
            set_enableWordWrapping->Invoke<void>(textComponent, false);
            set_alignment->Invoke<void>(textComponent, 4098);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, 10.0f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        } else if (isCardName) {
            set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(186.0f, 90.0f));
            set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(-22.0f, -100.0f));
            set_enableWordWrapping->Invoke<void>(textComponent, true);
            set_alignment->Invoke<void>(textComponent, 4098);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, 20.0f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        } else if (isMissionTitle) {
            // Keep the box's left edge where it is (pivot-aware) and end it
            // left of the tower icon: width 225. Long titles wrap onto two
            // lines: height 90 centred on y = 83 with -30 line spacing
            // (word wrapping on).
            const float leftEdge = ap.x - sd.x * pivot.x;
            set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(225.0f, 90.0f));
            set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(leftEdge + 225.0f * pivot.x, 83.0f - 90.0f * (0.5f - pivot.y)));
            set_lineSpacing->Invoke<void>(textComponent, -30.0f);
            set_characterSpacing->Invoke<void>(textComponent, 0.0f);
            set_enableWordWrapping->Invoke<void>(textComponent, true);
            set_alignment->Invoke<void>(textComponent, 4097);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, 24.0f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        } else {
            const float targetWidth = 120.0f;
            set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sd.y));
            set_enableWordWrapping->Invoke<void>(textComponent, false);
            set_alignment->Invoke<void>(textComponent, 4097);
            set_fontSizeMax->Invoke<void>(textComponent, design);
            set_fontSizeMin->Invoke<void>(textComponent, 12.0f);
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }

        static int logCount = 0;
        if (logCount < 6) {
            ++logCount;
            Log::InfoFmt("[CompanyEnjoyLabel] obj=%s path=%s sd=(%.1f,%.1f) ap=(%.1f,%.1f) pivot=%.2f design=%.2f spacing=%.1f",
                         objName.c_str(), path.c_str(), sd.x, sd.y, ap.x, ap.y, pivot.x, design,
                         get_characterSpacing->Invoke<float>(textComponent));
        }
        busy = false;
    }

    // The game strips '\n' from some strings before showing them on one line
    // (story header title, character short profiles). Harmless for JP, but our
    // multi-line EN translations come out glued ("ActuallyWant"). Map each
    // translated value's newline-stripped form back to a space-joined form.
    bool RestoreJoinedLineBreaks(const std::string& text, std::string* ret) {
        if (!ret || text.size() < 8 || text.size() > 600 || text.find('\n') != std::string::npos) return false;
        static std::unordered_map<std::string, std::string> joined;
        static size_t builtFrom = 0;
        static std::mutex joinedMutex;
        std::lock_guard<std::mutex> guard(joinedMutex);
        {
            std::shared_lock<std::shared_mutex> lock(Local::localDataMutex);
            if (builtFrom != Local::translatedText.size()) {
                joined.clear();
                for (const auto& v : Local::translatedText) {
                    if (v.find('\n') == std::string::npos) continue;
                    std::string stripped, spaced;
                    for (char c : v) {
                        if (c == '\r') continue;
                        if (c == '\n') {
                            if (!spaced.empty() && spaced.back() != ' ') spaced += ' ';
                            continue;
                        }
                        if (c == ' ' && !spaced.empty() && spaced.back() == ' ') { stripped += c; continue; }
                        stripped += c;
                        spaced += c;
                    }
                    if (stripped == spaced || Local::translatedText.contains(stripped)) continue;
                    joined.emplace(std::move(stripped), std::move(spaced));
                }
                builtFrom = Local::translatedText.size();
            }
        }
        if (joined.empty()) return false;
        // Peel leading/trailing rich-text tags (e.g. "<size=90%>...</size>").
        size_t b = 0, e = text.size();
        while (b < e && text[b] == '<') { auto c = text.find('>', b); if (c == std::string::npos || c >= e) break; b = c + 1; }
        while (e > b && text[e - 1] == '>') { auto o = text.rfind('<', e - 1); if (o == std::string::npos || o < b) break; e = o; }
        const std::string core = text.substr(b, e - b);
        // Whole core, or a suffix after a space (e.g. "Ep. 1 " + title).
        for (size_t pos = 0; pos < core.size();) {
            auto it = joined.find(core.substr(pos));
            if (it != joined.end()) {
                *ret = text.substr(0, b) + core.substr(0, pos) + it->second + text.substr(e);
                return true;
            }
            auto sp = core.find(' ', pos);
            if (sp == std::string::npos) break;
            pos = sp + 1;
        }
        return false;
    }

    bool GetGenericTextJoinFix(const std::string& origText, std::string* newStr, bool allowNewlineSplit = false) {
        if (Local::GetGenericText(origText, newStr, allowNewlineSplit)) return true;
        return RestoreJoinedLineBreaks(origText, newStr);
    }

    // ---- In-game server switch: guess the current screen from the UI text paths ----
    // The first segment of the component path names the screen root (e.g. "Title/...").
    // The latest probe is always remembered, but the path is computed at most once every 300 ms:
    // if the throttle skips, the next hook call after the window processes the stored probe
    // instead of a later screen being lost. All Unity calls stay on the hook (main) thread.
    void ProbeScreenRoot(void* textComponent) {
        if (!textComponent) return;

        static auto lastProbe = std::chrono::steady_clock::time_point{};
        static std::string lastRoot{};
        static void* pendingProbe = nullptr;

        // Cheap, on every probe: keep only the most recent pending component.
        pendingProbe = textComponent;

        const auto now = std::chrono::steady_clock::now();
        if (lastProbe.time_since_epoch().count() != 0 &&
            now - lastProbe < std::chrono::milliseconds(300)) {
            // The stored probe is flushed by the next hook call once the window has passed.
            return;
        }
        lastProbe = now;

        void* probe = pendingProbe;
        pendingProbe = nullptr;
        if (!probe || !IsNativeObjectAlive(probe)) return;

        std::string path;
        try {
            path = GetUnityComponentPath(probe);
        }
        catch (...) {
            return;
        }
        if (path.empty() || path[0] == '<') return;

        // Unnamed transforms produce a leading separator.
        const auto start = path.find_first_not_of('/');
        if (start == std::string::npos) return;
        const auto end = path.find('/', start);
        std::string root =
            path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        // Drop the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = root.find(" [component=");
        if (componentSuffix != std::string::npos) root.erase(componentSuffix);
        if (root.empty() || root == lastRoot) return;

        lastRoot = root;
        Log::InfoFmt("ServerSwitch: screen root -> %s", root.c_str());
        Log::SetScreenRoot(root);
    }

    // Issue #22: deck builder Equipment photo stat names (DeckSupportPhotoListCell AbilityName) autosize with fontSizeMax 16, far smaller than their values. Raise the cap; autosize still shrinks long names to fit the 240-wide rect.
    void FitDeckSupportPhotoAbilityName(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        if (GetUnityObjectName(textComponent) != "AbilityName") return;
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("DeckSupportPhotoListCell") == std::string::npos ||
            path.find("/Abilities/") == std::string::npos) return;

        constexpr float kDeckSupportPhotoNameMax = 26.0f;

        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!get_fontSizeMax || !set_fontSizeMax || !set_enableWordWrapping || !set_enableAutoSizing) return;

        if (get_fontSizeMax->Invoke<float>(textComponent) >= kDeckSupportPhotoNameMax - 0.01f) return;

        set_enableWordWrapping->Invoke<void>(textComponent, false);
        set_fontSizeMax->Invoke<void>(textComponent, kDeckSupportPhotoNameMax);
        set_enableAutoSizing->Invoke<void>(textComponent, true);
        static int logCount = 0;
        if (logCount < 3) {
            ++logCount;
            Log::InfoFmt("[DeckSupportPhotoName] path=%s max=%.1f", path.c_str(), kDeckSupportPhotoNameMax);
        }
    }

    // Issue #22: Photo Settings stat names (DeckPhotoEditScreen .../Abilitys/DeckCommonAbility (n)/AbilityName)
    // wrap long EN names. Keep them on one line; when the row's AbilityValue is hidden or empty
    // (e.g. "Grant · ..." rows) widen the name over the value column so autosize does not shrink it.
    // Rows are reused between photos, so the width is recomputed on every name or value text set.
    // Also applied to the deck builder Equipment panel (DeckSupportPhotoListCell .../Abilities/...).
    float GetTextRectWidth(void* textComponent);
    struct DeckPhotoEditRow {
        void* name = nullptr;
        void* value = nullptr;
        float nameBaseW = -1.0f;
    };
    static std::unordered_map<void*, DeckPhotoEditRow> deckPhotoEditRows;

    static bool DeckPhotoEditValueVisible(void* value, const std::string* pendingText) {
        static auto get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto get_activeSelf = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeSelf");
        static auto get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        if (!value || !IsNativeObjectAlive(value)) return false;
        if (get_gameObject && get_activeSelf) {
            void* go = get_gameObject->Invoke<void*>(value);
            if (go && !get_activeSelf->Invoke<bool>(go)) return false;
        }
        std::string s;
        if (pendingText) {
            s = *pendingText;
        } else if (get_text) {
            auto* str = get_text->Invoke<Il2cppString*>(value);
            s = str ? str->ToString() : std::string();
        } else {
            return true;
        }
        return s.find_first_not_of(" \t\r\n") != std::string::npos;
    }

    void FitDeckPhotoEditAbilityName(void* textComponent, const std::string& text) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        const std::string objName = GetUnityObjectName(textComponent);
        const bool isName = objName == "AbilityName";
        const bool isValue = objName == "AbilityValue";
        if (!isName && !isValue) return;
        static thread_local bool busy = false;
        if (busy) return;
        const std::string path = GetUnityComponentPath(textComponent);
        // Photo Settings rows and the deck builder Equipment panel cells share the DeckCommonAbility row layout.
        const bool photoEdit = path.find("DeckPhotoEditScreen") != std::string::npos &&
                               path.find("/Abilitys/") != std::string::npos;
        const bool equipCell = path.find("DeckSupportPhotoListCell") != std::string::npos &&
                               path.find("/Abilities/") != std::string::npos;
        if (!photoEdit && !equipCell) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (!get_transform || !get_parent || !get_pivot || !set_sizeDelta || !set_anchoredPosition ||
            !get_enableWordWrapping || !set_enableWordWrapping) return;

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return;
        void* row = get_parent->Invoke<void*>(tr);
        if (!row) return;
        auto& r = deckPhotoEditRows[row];
        if (isName) r.name = textComponent; else r.value = textComponent;
        if (!r.name || !IsNativeObjectAlive(r.name)) return;

        // Value not seen yet for this row: keep the game's width.
        if (!r.value || !IsNativeObjectAlive(r.value)) return;

        ImageDebugVector2 sd{};
        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(r.name, true, &sd) || !ReadRectTransformVec2(r.name, false, &ap)) return;
        if (r.nameBaseW < 0.0f) r.nameBaseW = sd.x;
        // AbilityValue's width collapses to 0 when its text is empty (it fits its content),
        // so widen the name to the row's width rather than adding the value's width.
        // Component.get_transform on a Transform returns itself, so this reads the row rect.
        const float rowW = GetTextRectWidth(row);
        if (rowW <= r.nameBaseW) return;

        const bool visible = DeckPhotoEditValueVisible(r.value, isValue ? &text : nullptr);
        const float target = visible ? r.nameBaseW : rowW;
        if (std::fabs(target - sd.x) < 0.5f) return;

        void* nameTr = get_transform->Invoke<void*>(r.name);
        if (!nameTr) return;
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(nameTr);
        const float delta = target - sd.x;
        busy = true;
        set_sizeDelta->Invoke<void>(nameTr, UnityResolve::UnityType::Vector2(target, sd.y));
        set_anchoredPosition->Invoke<void>(nameTr, UnityResolve::UnityType::Vector2(ap.x + delta * pivot.x, ap.y));
        busy = false;

        static int logCount = 0;
        if (logCount < 20) {
            ++logCount;
            Log::InfoFmt("[DeckPhotoEditName] path=%s valueVisible=%d w=%.1f->%.1f pivot=%.2f",
                         path.c_str(), visible ? 1 : 0, sd.x, target, pivot.x);
        }
    }

    size_t Utf8CharCount(const std::string& s);

    // Runs after a deck photo stat name/value text has been set (so the name is the localized text).
    // Long names next to a visible value (e.g. "Enhancement Effect Extension Skill" + "Lv3") wrap
    // onto two lines instead of autosizing down to a tiny font; other names stay on one line.
    void RefreshDeckPhotoNameWrap(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        const std::string objName = GetUnityObjectName(textComponent);
        if (objName != "AbilityName" && objName != "AbilityValue") return;
        static thread_local bool busy = false;
        if (busy) return;
        const std::string path = GetUnityComponentPath(textComponent);
        const bool photoEdit = path.find("DeckPhotoEditScreen") != std::string::npos &&
                               path.find("/Abilitys/") != std::string::npos;
        const bool equipCell = path.find("DeckSupportPhotoListCell") != std::string::npos &&
                               path.find("/Abilities/") != std::string::npos;
        if (!photoEdit && !equipCell) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (!get_transform || !get_parent || !get_text || !get_enableWordWrapping || !set_enableWordWrapping) return;

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return;
        void* row = get_parent->Invoke<void*>(tr);
        if (!row) return;
        auto it = deckPhotoEditRows.find(row);
        if (it == deckPhotoEditRows.end()) return;
        void* name = it->second.name;
        void* value = it->second.value;
        if (!name || !IsNativeObjectAlive(name)) return;

        // Value not registered (yet) or gone: treat it as hidden, so the name stays on one line.
        const bool visible = value && IsNativeObjectAlive(value) && DeckPhotoEditValueVisible(value, nullptr);
        auto* nameStr = get_text->Invoke<Il2cppString*>(name);
        const std::string nameText = nameStr ? nameStr->ToString() : std::string();
        const bool wantWrap = visible && Utf8CharCount(nameText) > 22;
        if (get_enableWordWrapping->Invoke<bool>(name) == wantWrap) return;
        busy = true;
        set_enableWordWrapping->Invoke<void>(name, wantWrap);
        busy = false;
    }

    // Runs RefreshDeckPhotoNameWrap when a text hook returns, on every exit path, after the original setter.
    struct DeckPhotoNameWrapOnExit {
        void* self;
        ~DeckPhotoNameWrapOnExit() { RefreshDeckPhotoNameWrap(self); }
    };

    // Issue #25: Sort / Filter sheets (photo, card, accessory ... "*FilterSheet*") have EN labels that
    // overflow into neighbouring toggles or wrap one syllable per line ("Dese / lect / All").
    // Keep each label on one line and let TMP autosize shrink it to its own rect.
    struct FilterSheetLabelInfo {
        int instanceId;
        bool match;
        bool isButtonLabel; // "SelectAll" / "DeselectAll" header button (itself or its parent)
        bool isCellLabel;   // checkbox / radio label under .../TouchArea/Label
        float designSize;
    };
    static std::unordered_map<void*, FilterSheetLabelInfo> filterSheetLabels;

    // Returns the cache entry for a TMP component, or nullptr when it is not under a *FilterSheet* path.
    FilterSheetLabelInfo* GetFilterSheetLabelInfo(void* textComponent) {
        if (!textComponent) return nullptr;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return nullptr;

        static auto getInstanceId = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "GetInstanceID");
        if (!getInstanceId) return nullptr;
        int id = getInstanceId->Invoke<int>(textComponent);

        // The sheet root sits deeper than GetUnityComponentPath's default depth, and walking 30
        // parents on every text set is costly, so cache the per-component result.
        auto cached = filterSheetLabels.find(textComponent);
        if (cached != filterSheetLabels.end() && cached->second.instanceId == id) {
            if (cached->second.match) return &cached->second;
            return nullptr;
        }
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        if (!get_transform) return nullptr;
        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return nullptr;
        const std::string path = GetUnityTransformPath(tr, 30);
        const bool match = path.find("FilterSheet") != std::string::npos;
        bool isButtonLabel = false;
        bool isCellLabel = false;
        if (match) {
            const std::string name = GetUnityObjectName(textComponent);
            isButtonLabel = name == "SelectAll" || name == "DeselectAll";
            if (!isButtonLabel && get_parent) {
                // Idols group: the TMP lives on a "Text" child of the "SelectAll" / "DeselectAll" button.
                void* parent = get_parent->Invoke<void*>(tr);
                if (parent) {
                    const std::string parentName = GetUnityObjectName(parent);
                    isButtonLabel = parentName == "SelectAll" || parentName == "DeselectAll";
                }
            }
            // Checkbox / radio labels: ".../<Options>/Checkbox(Clone)/TouchArea/Label" and
            // ".../CharacterCheckbox(Clone)/TouchArea/Content/Label". Group titles are not "Label".
            isCellLabel = name == "Label" && path.find("/TouchArea/") != std::string::npos;
        }
        if (filterSheetLabels.size() > 4096) filterSheetLabels.clear();
        FilterSheetLabelInfo& info = filterSheetLabels[textComponent] = {id, match, isButtonLabel, isCellLabel, 0.0f};
        return match ? &info : nullptr;
    }

    // ---------------------------------------------------------------------------------------
    // Issue #25 follow-up (layout-driven Sort / Filter sheet labels).
    // ---------------------------------------------------------------------------------------

    // Header buttons ("Select All" / "Deselect All") are 120 units wide and anchored to the
    // right of their group row. With TMP auto-size they floor at 50% and become unreadable.
    // Widen each once from the geometry captured the first time it is seen (#25):
    //   SelectAll  -> 200 wide, right edge kept
    //   DeselectAll -> 240 wide, right edge moved left by the same amount so the gap between
    //                  the two buttons stays what it was originally.
    constexpr float kFilterSheetSelectAllWidth = 200.0f;
    constexpr float kFilterSheetDeselectAllWidth = 240.0f;

    struct FilterSheetButtonGeom {
        int instanceId;
        float width;
        float height;
        float anchorX;
        float anchorY;
        float pivotX;
        bool applied;
    };
    static std::unordered_map<void*, FilterSheetButtonGeom> filterSheetButtons;

    // Captures the original geometry of a button RectTransform once and copies it into `out`.
    // Entries are validated by instance id because Unity recycles objects/pointers.
    bool GetFilterSheetButtonGeom(void* rectTransform, FilterSheetButtonGeom* out) {
        if (!rectTransform || !out) return false;
        static auto getInstanceId = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "GetInstanceID");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        if (!getInstanceId || !get_pivot) return false;

        const int id = getInstanceId->Invoke<int>(rectTransform);
        auto cached = filterSheetButtons.find(rectTransform);
        if (cached != filterSheetButtons.end() && cached->second.instanceId == id) {
            *out = cached->second;
            return true;
        }

        ImageDebugVector2 sd{};
        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(rectTransform, true, &sd)) return false;
        if (!ReadRectTransformVec2(rectTransform, false, &ap)) return false;
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(rectTransform);

        if (filterSheetButtons.size() > 1024) filterSheetButtons.clear();
        const FilterSheetButtonGeom geom{id, sd.x, sd.y, ap.x, ap.y, pivot.x, false};
        filterSheetButtons[rectTransform] = geom;
        *out = geom;
        return true;
    }

    void MarkFilterSheetButtonApplied(void* rectTransform, int instanceId) {
        auto it = filterSheetButtons.find(rectTransform);
        if (it != filterSheetButtons.end() && it->second.instanceId == instanceId) it->second.applied = true;
    }

    void ApplyFilterSheetButtonPairImpl(void* textComponent) {
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        if (!get_transform || !get_parent || !get_childCount || !get_child || !set_sizeDelta || !set_anchoredPosition) return;

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return;
        void* buttonTr = nullptr;
        const std::string selfName = GetUnityObjectName(tr);
        if (selfName == "SelectAll" || selfName == "DeselectAll") {
            buttonTr = tr;
        } else {
            // Idols group: the text component is a child of the button; resize the parent.
            void* parent = get_parent->Invoke<void*>(tr);
            if (parent) {
                const std::string parentName = GetUnityObjectName(parent);
                if (parentName == "SelectAll" || parentName == "DeselectAll") buttonTr = parent;
            }
        }
        if (!buttonTr) return;

        // The two buttons are siblings inside the group row; find both so the original gap can
        // be preserved.
        void* row = get_parent->Invoke<void*>(buttonTr);
        if (!row) return;
        void* selectTr = nullptr;
        void* deselectTr = nullptr;
        const int count = get_childCount->Invoke<int>(row);
        for (int i = 0; i < count; ++i) {
            void* child = get_child->Invoke<void*>(row, i);
            if (!child) continue;
            const std::string name = GetUnityObjectName(child);
            if (name == "SelectAll") selectTr = child;
            else if (name == "DeselectAll") deselectTr = child;
        }
        if (!selectTr && !deselectTr) return;

        FilterSheetButtonGeom s{};
        FilterSheetButtonGeom d{};
        const bool hasSelect = selectTr && GetFilterSheetButtonGeom(selectTr, &s);
        const bool hasDeselect = deselectTr && GetFilterSheetButtonGeom(deselectTr, &d);
        if ((!hasSelect || s.applied) && (!hasDeselect || d.applied)) return;

        // RectTransform right edge in parent space, from pivot: right = ap.x + (1 - pivot.x) * w.
        const float selectRight = s.anchorX + (1.0f - s.pivotX) * s.width;
        const float selectRightNew = selectRight;
        const float selectLeftNew = selectRightNew - kFilterSheetSelectAllWidth;
        // Original gap between DeselectAll's right edge and SelectAll's left edge.
        const float originalGap = (hasSelect && hasDeselect)
                                      ? (s.anchorX - s.pivotX * s.width) - (d.anchorX + (1.0f - d.pivotX) * d.width)
                                      : 0.0f;
        const float deselectRightNew = hasSelect
                                           ? selectLeftNew - originalGap
                                           : d.anchorX + (1.0f - d.pivotX) * d.width;

        static int logCount = 0;

        if (hasSelect && !s.applied) {
            const float newAnchorX = selectRightNew - (1.0f - s.pivotX) * kFilterSheetSelectAllWidth;
            set_sizeDelta->Invoke<void>(selectTr, UnityResolve::UnityType::Vector2(kFilterSheetSelectAllWidth, s.height));
            set_anchoredPosition->Invoke<void>(selectTr, UnityResolve::UnityType::Vector2(newAnchorX, s.anchorY));
            MarkFilterSheetButtonApplied(selectTr, s.instanceId);
            if (logCount < 20) {
                ++logCount;
                Log::InfoFmt("[FilterSheetButton] path=%s size=%.1fx%.1f->%.1fx%.1f ap=(%.1f,%.1f)->(%.1f,%.1f)",
                             GetUnityComponentPath(selectTr).c_str(), s.width, s.height, kFilterSheetSelectAllWidth,
                             s.height, s.anchorX, s.anchorY, newAnchorX, s.anchorY);
            }
        }

        if (hasDeselect && !d.applied) {
            const float newAnchorX = deselectRightNew - (1.0f - d.pivotX) * kFilterSheetDeselectAllWidth;
            set_sizeDelta->Invoke<void>(deselectTr, UnityResolve::UnityType::Vector2(kFilterSheetDeselectAllWidth, d.height));
            set_anchoredPosition->Invoke<void>(deselectTr, UnityResolve::UnityType::Vector2(newAnchorX, d.anchorY));
            MarkFilterSheetButtonApplied(deselectTr, d.instanceId);
            if (logCount < 20) {
                ++logCount;
                Log::InfoFmt("[FilterSheetButton] path=%s size=%.1fx%.1f->%.1fx%.1f ap=(%.1f,%.1f)->(%.1f,%.1f)",
                             GetUnityComponentPath(deselectTr).c_str(), d.width, d.height, kFilterSheetDeselectAllWidth,
                             d.height, d.anchorX, d.anchorY, newAnchorX, d.anchorY);
            }
        }
    }

    // Sets the guarded flag for its lifetime and clears it on every exit path (early returns included).
    struct ScopedThreadFlag {
        bool& flag;
        explicit ScopedThreadFlag(bool& f) : flag(f) { flag = true; }
        ~ScopedThreadFlag() { flag = false; }
        ScopedThreadFlag(const ScopedThreadFlag&) = delete;
        ScopedThreadFlag& operator=(const ScopedThreadFlag&) = delete;
    };

    // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
    void ApplyFilterSheetButtonPair(void* textComponent) {
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);
        ApplyFilterSheetButtonPairImpl(textComponent);
    }

    // Checkbox / radio labels are laid out by a GridLayoutGroup (or a row layout) that sizes each
    // label rect to the text's preferred width, so TMP auto-size never has to shrink anything.
    // Measure the preferred width at the original font size instead and scale the font to fit
    // the cell: at most 1.0x, at least 0.55x of the original size, on one line.
    constexpr float kFilterSheetCellLabelIndent = 70.0f;          // label start inside its cell
    constexpr float kFilterSheetCharacterIndent = 155.0f;         // idol cells have a portrait first
    constexpr float kFilterSheetCellLabelRightMargin = 8.0f;      // breathing room inside the cell
    constexpr float kFilterSheetCellLabelMinScale = 0.55f;

    // Set while measuring one label's preferred width: TMP re-enters PopulateTextBackingArray
    // from there, and only that label's call is skipped.
    static thread_local void* filterSheetMeasuringComponent = nullptr;

    // Previous behaviour for a checkbox / radio label the cell fit cannot size: TMP auto-size
    // from 50% to 100% of the design size, on one line.
    void ApplyFilterSheetCellLabelFallback(void* textComponent, float design) {
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto get_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMin");
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (!textComponent || design <= 1.0f) return;
        if (!set_fontSizeMax || !get_fontSizeMax || !set_fontSizeMin || !get_fontSizeMin || !get_enableAutoSizing ||
            !set_enableAutoSizing || !get_enableWordWrapping || !set_enableWordWrapping) return;

        if (get_enableWordWrapping->Invoke<bool>(textComponent)) {
            set_enableWordWrapping->Invoke<void>(textComponent, false);
        }
        if (std::fabs(get_fontSizeMax->Invoke<float>(textComponent) - design) > 0.01f) {
            set_fontSizeMax->Invoke<void>(textComponent, design);
        }
        if (std::fabs(get_fontSizeMin->Invoke<float>(textComponent) - design * 0.5f) > 0.01f) {
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
        }
        if (!get_enableAutoSizing->Invoke<bool>(textComponent)) {
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }
    }

    // GridLayoutGroup.cellSize of the options container, or 0 when the container has none.
    float ReadFilterSheetCellWidth(void* containerTransform) {
        static auto get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
        static auto get_cellSize = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "GridLayoutGroup", "get_cellSize");
        static UnityResolve::Class* gridClass = Il2cppUtils::GetClass("UnityEngine.UI.dll", "UnityEngine.UI", "GridLayoutGroup");
        if (!get_gameObject || !getComponent || !get_cellSize || !gridClass || !containerTransform) return 0.0f;

        void* go = get_gameObject->Invoke<void*>(containerTransform);
        if (!go) return 0.0f;
        void* grid = getComponent->Invoke<void*>(go, gridClass->GetType());
        if (!grid || !IsNativeObjectAlive(grid)) return 0.0f;
        return get_cellSize->Invoke<UnityResolve::UnityType::Vector2>(grid).x;
    }

    // The "Type" group's options container ("RetocuhOptions" (sic), path ".../FilterGroup/RetouchRoot/RetocuhOptions")
    // ships a 321-wide GridLayoutGroup cell, which shrinks its labels although the row has room for
    // two 460-wide cells ("AbilityOptions" already uses 460). Widen it to 460 once, height unchanged.
    // Returns the effective (possibly widened) cell width.
    constexpr float kFilterSheetTypeCellWidenedWidth = 460.0f;
    float WidenFilterSheetTypeCellIfNeeded(void* containerTransform) {
        float cellWidth = ReadFilterSheetCellWidth(containerTransform);
        if (cellWidth <= 1.0f) return cellWidth;
        if (std::fabs(cellWidth - kFilterSheetTypeCellWidenedWidth) < 0.01f) return cellWidth;

        const std::string containerName = GetUnityObjectName(containerTransform);
        if (containerName != "RetocuhOptions") return cellWidth;
        const std::string path = GetUnityTransformPath(containerTransform, 30);
        if (path.find("FilterGroup") == std::string::npos) return cellWidth;

        static auto get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
        static auto get_cellSize = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "GridLayoutGroup", "get_cellSize");
        static auto set_cellSize = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "GridLayoutGroup", "set_cellSize", {"UnityEngine.Vector2"});
        static UnityResolve::Class* gridClass = Il2cppUtils::GetClass("UnityEngine.UI.dll", "UnityEngine.UI", "GridLayoutGroup");
        if (!get_gameObject || !getComponent || !get_cellSize || !set_cellSize || !gridClass || !containerTransform) return cellWidth;

        void* go = get_gameObject->Invoke<void*>(containerTransform);
        if (!go) return cellWidth;
        void* grid = getComponent->Invoke<void*>(go, gridClass->GetType());
        if (!grid || !IsNativeObjectAlive(grid)) return cellWidth;

        const auto oldSize = get_cellSize->Invoke<UnityResolve::UnityType::Vector2>(grid);
        set_cellSize->Invoke<void>(grid, UnityResolve::UnityType::Vector2(kFilterSheetTypeCellWidenedWidth, oldSize.y));
        Log::InfoFmt("[FilterSheetCell] path=%s widened Type cell %.1f -> %.1f",
                     path.c_str(), oldSize.x, kFilterSheetTypeCellWidenedWidth);
        return kFilterSheetTypeCellWidenedWidth;
    }

    // Number of cells the container actually puts in its first row.
    int ReadFilterSheetColumnCount(void* containerTransform) {
        static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        if (!get_childCount || !get_child || !containerTransform) return 0;
        const int count = get_childCount->Invoke<int>(containerTransform);
        if (count <= 0) return 0;
        void* firstChild = get_child->Invoke<void*>(containerTransform, 0);
        ImageDebugVector2 first{};
        if (!firstChild || !ReadRectTransformVec2(firstChild, false, &first)) return 0;
        int columns = 0;
        for (int i = 0; i < count; ++i) {
            void* child = get_child->Invoke<void*>(containerTransform, i);
            ImageDebugVector2 pos{};
            if (child && ReadRectTransformVec2(child, false, &pos) && std::fabs(pos.y - first.y) < 1.0f) ++columns;
        }
        return columns;
    }

    // Runs after the translated text has been set, so the preferred width is measured on it.
    void FitFilterSheetCellLabel(void* textComponent, FilterSheetLabelInfo* info) {
        if (!textComponent || !info || !info->isCellLabel) return;
        if (filterSheetMeasuringComponent == textComponent) return;

        static thread_local bool busy = false;
        if (busy) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto get_preferredWidth = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_preferredWidth");
        if (!get_transform || !get_parent || !get_fontSize || !set_fontSize || !get_enableAutoSizing ||
            !set_enableAutoSizing || !get_enableWordWrapping || !set_enableWordWrapping) return;

        const float design = info->designSize > 1.0f ? info->designSize : get_fontSize->Invoke<float>(textComponent);
        if (design <= 1.0f) return;
        if (!get_preferredWidth) {
            static int logged = 0;
            if (logged < 1) {
                ++logged;
                Log::InfoFmt("[FilterSheetCell] preferredWidth method missing; using TMP auto-size");
            }
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }

        ScopedThreadFlag busyGuard(busy);

        void* labelTr = get_transform->Invoke<void*>(textComponent);
        if (!labelTr) {
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }

        // Walk up to the cell: Checkbox(Clone) / RadioButton(Clone) / CharacterCheckbox(Clone).
        void* cellTr = nullptr;
        void* current = get_parent->Invoke<void*>(labelTr);
        for (int depth = 0; current && depth < 4; ++depth) {
            const std::string name = GetUnityObjectName(current);
            if (name.find("Checkbox") != std::string::npos || name.find("RadioButton") != std::string::npos) {
                cellTr = current;
                break;
            }
            current = get_parent->Invoke<void*>(current);
        }
        if (!cellTr) {
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }
        void* containerTr = get_parent->Invoke<void*>(cellTr);
        if (!containerTr) {
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }

        const int columns = ReadFilterSheetColumnCount(containerTr);
        float cellWidth = WidenFilterSheetTypeCellIfNeeded(containerTr);
        const char* layoutName = cellWidth > 1.0f ? "GridLayoutGroup" : "none";
        if (cellWidth <= 1.0f) {
            const float containerWidth = GetTextRectWidth(containerTr);
            if (columns <= 0 || containerWidth <= 1.0f) {
                static std::unordered_set<void*> loggedUnknown;
                if (loggedUnknown.size() < 40 && loggedUnknown.insert(containerTr).second) {
                    Log::InfoFmt("[FilterSheetCell] path=%s no cell size (layout=%s cols=%d rectW=%.1f); using TMP auto-size",
                                 GetUnityTransformPath(containerTr, 30).c_str(), layoutName, columns, containerWidth);
                }
                ApplyFilterSheetCellLabelFallback(textComponent, design);
                return;
            }
            cellWidth = containerWidth / (float)columns;
        }

        const std::string cellName = GetUnityObjectName(cellTr);
        const float indent = cellName.find("CharacterCheckbox") != std::string::npos
                                 ? kFilterSheetCharacterIndent
                                 : kFilterSheetCellLabelIndent;
        const float available = cellWidth - indent - kFilterSheetCellLabelRightMargin;

        // One capped diagnostic line per options container.
        static std::unordered_set<void*> loggedContainers;
        static int containerLogCount = 0;
        if (containerLogCount < 40 && loggedContainers.insert(containerTr).second) {
            ++containerLogCount;
            Log::InfoFmt("[FilterSheetCell] path=%s layout=%s cellW=%.1f cols=%d avail=%.1f",
                         GetUnityTransformPath(containerTr, 30).c_str(), layoutName, cellWidth, columns, available);
        }

        if (available <= 5.0f) {
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }

        // One line, no auto-size: the size is explicit so it does not depend on the rect width.
        if (get_enableWordWrapping->Invoke<bool>(textComponent)) {
            set_enableWordWrapping->Invoke<void>(textComponent, false);
        }
        if (get_enableAutoSizing->Invoke<bool>(textComponent)) {
            set_enableAutoSizing->Invoke<void>(textComponent, false);
        }
        // Never measure a size left over from an earlier pass / pooled cell.
        if (std::fabs(get_fontSize->Invoke<float>(textComponent) - design) > 0.01f) {
            set_fontSize->Invoke<void>(textComponent, design);
        }

        float preferredWidth = 0.0f;
        filterSheetMeasuringComponent = textComponent;
        preferredWidth = get_preferredWidth->Invoke<float>(textComponent);
        filterSheetMeasuringComponent = nullptr;

        if (preferredWidth <= 1.0f) {
            ApplyFilterSheetCellLabelFallback(textComponent, design);
            return;
        }

        float scale = available / preferredWidth;
        if (scale > 1.0f) scale = 1.0f;
        if (scale < kFilterSheetCellLabelMinScale) scale = kFilterSheetCellLabelMinScale;
        const float newSize = design * scale;
        if (std::fabs(get_fontSize->Invoke<float>(textComponent) - newSize) > 0.01f) {
            set_fontSize->Invoke<void>(textComponent, newSize);
        }
    }

    // Runs the cell-label fit when a text hook returns, on every exit path, after the setter.
    struct FilterSheetCellLabelOnExit {
        void* self;
        ~FilterSheetCellLabelOnExit() {
            if (self) FitFilterSheetCellLabel(self, GetFilterSheetLabelInfo(self));
        }
    };

    // Issue #28: on the Photo Settings screen (DeckPhotoEditScreen) the translated idol name
    // ("Title") is wider than the gap to the power labels (PowerLabel / SoloPower / ChangePower)
    // and overflows into them. Keep it on one line and shrink the font until it ends 16 units
    // left of the sibling that starts furthest left, clamped to 50%–100% of the design size.
    struct PhotoHeaderTitleInfo {
        int instanceId;
        bool match;
        float designSize; // captured once per instance, never re-captured (never ratchets)
    };
    static std::unordered_map<void*, PhotoHeaderTitleInfo> photoHeaderTitles;

    PhotoHeaderTitleInfo* GetPhotoHeaderTitleInfo(void* textComponent) {
        if (!textComponent) return nullptr;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return nullptr;

        static auto getInstanceId = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "GetInstanceID");
        if (!getInstanceId) return nullptr;
        int id = getInstanceId->Invoke<int>(textComponent);

        auto cached = photoHeaderTitles.find(textComponent);
        if (cached != photoHeaderTitles.end() && cached->second.instanceId == id) {
            if (cached->second.match) return &cached->second;
            return nullptr;
        }
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        if (!get_transform) return nullptr;
        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return nullptr;
        if (GetUnityObjectName(tr) != "Title") {
            if (photoHeaderTitles.size() < 4096) {
                photoHeaderTitles[textComponent] = {id, false, 0.0f};
            }
            return nullptr;
        }
        // The Photo Settings screen root sits deeper than GetUnityComponentPath's default depth.
        const std::string path = GetUnityTransformPath(tr, 30);
        const bool match = path.find("DeckPhotoEditScreen") != std::string::npos &&
                           path.find("/Views/") != std::string::npos;
        
        // Capture design size the first time we see this instance, before any modification.
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        float designSize = 0.0f;
        if (get_enableAutoSizing && get_fontSizeMax && get_fontSize) {
            if (get_enableAutoSizing->Invoke<bool>(textComponent)) {
                designSize = get_fontSizeMax->Invoke<float>(textComponent);
            } else {
                designSize = get_fontSize->Invoke<float>(textComponent);
            }
        }
        
        if (photoHeaderTitles.size() > 4096) photoHeaderTitles.clear();
        photoHeaderTitles[textComponent] = {id, match, designSize};
        return match ? &photoHeaderTitles[textComponent] : nullptr;
    }

    // Left edge (x) of a RectTransform in the parent's space.
    // Formula: localPosition.x + rect.x (rect xMin = -pivot.x * width).
    // All rects share the same parent, so they are directly comparable.
    bool ReadPhotoHeaderLeftEdge(void* rectTransform, void* parentTransform, float parentWidth, float* outLeft) {
        if (!rectTransform || !parentTransform || !outLeft) return false;
        static auto get_localPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition");
        static auto get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        if (!get_localPosition || !get_rect) return false;
        
        const auto localPos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(rectTransform);
        const float rectX = get_rect->Invoke<UnityResolve::UnityType::Rect>(rectTransform).fX;
        *outLeft = localPos.x + rectX;
        return true;
    }

    // Same rule GetPhotoHeaderTitleInfo uses to capture the design size: fontSizeMax while TMP
    // auto-sizing is on, otherwise fontSize.
    bool ReadPhotoHeaderDesignSize(void* textComponent, float* outDesign) {
        if (!textComponent || !outDesign) return false;
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        if (!get_enableAutoSizing || !get_fontSize || !get_fontSizeMax) return false;
        *outDesign = get_enableAutoSizing->Invoke<bool>(textComponent)
                         ? get_fontSizeMax->Invoke<float>(textComponent)
                         : get_fontSize->Invoke<float>(textComponent);
        return true;
    }

    // Returns a design size safe to apply (> 1.0). When the cached value is invalid (e.g. the
    // getters failed while the component was not initialised yet), re-captures it with the same
    // rule and stores the new value in the cache entry if it is > 1.0. Returns false (caller must
    // not change the font) when the size is still invalid.
    bool ResolvePhotoHeaderDesignSize(PhotoHeaderTitleInfo* info, void* textComponent, float* outDesign) {
        if (!info || !outDesign) return false;
        if (info->designSize > 1.0f) {
            *outDesign = info->designSize;
            return true;
        }
        float design = 0.0f;
        if (ReadPhotoHeaderDesignSize(textComponent, &design) && design > 1.0f) {
            info->designSize = design;
            *outDesign = design;
            return true;
        }
        return false;
    }

    void ApplyPhotoHeaderTitleFallback(void* textComponent, float design) {
        if (!textComponent || design <= 1.0f) return;
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto get_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMin");
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        if (!set_fontSizeMax || !get_fontSizeMax || !set_fontSizeMin || !get_fontSizeMin ||
            !set_enableAutoSizing || !get_enableAutoSizing ||
            !set_enableWordWrapping || !get_enableWordWrapping) return;

        // One line: never wrap, TMP auto-size from 50% to 100% of the design size.
        if (get_enableWordWrapping->Invoke<bool>(textComponent)) {
            set_enableWordWrapping->Invoke<void>(textComponent, false);
        }
        if (std::fabs(get_fontSizeMax->Invoke<float>(textComponent) - design) > 0.01f) {
            set_fontSizeMax->Invoke<void>(textComponent, design);
        }
        if (std::fabs(get_fontSizeMin->Invoke<float>(textComponent) - design * 0.5f) > 0.01f) {
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
        }
        if (!get_enableAutoSizing->Invoke<bool>(textComponent)) {
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }
    }

    // Runs after the translated text has been set, so the preferred width is measured on it.
    void FitPhotoHeaderTitle(void* textComponent) {
        if (!textComponent) return;
        auto* info = GetPhotoHeaderTitleInfo(textComponent);
        if (!info) return;

        // Never apply an invalid design size (≤ 1.0): re-capture once, and bail if still invalid.
        float design = 0.0f;
        if (!ResolvePhotoHeaderDesignSize(info, textComponent, &design)) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto get_preferredWidth = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_preferredWidth");
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!get_transform || !get_parent || !get_childCount || !get_child ||
            !get_fontSize || !set_fontSize || !get_preferredWidth ||
            !get_enableWordWrapping || !set_enableWordWrapping ||
            !get_enableAutoSizing || !set_enableAutoSizing) return;

        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) return;
        void* parent = get_parent->Invoke<void*>(tr);
        if (!parent) {
            // Design size unknown: fall back to TMP auto-size on the current font size.
            ApplyPhotoHeaderTitleFallback(textComponent, get_fontSize->Invoke<float>(textComponent));
            return;
        }

        static auto get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        if (!get_rect) return;
        const float parentWidth = get_rect->Invoke<UnityResolve::UnityType::Rect>(parent).fWidth;

        // Left edge of the furthest-left power label, in parent space (same helper as the Title).
        float siblingLeft = 0.0f;
        bool haveSibling = false;
        const int count = get_childCount->Invoke<int>(parent);
        for (int i = 0; i < count && i < 64; ++i) {
            void* child = get_child->Invoke<void*>(parent, i);
            if (!child || !IsNativeObjectAlive(child)) continue;
            const std::string name = GetUnityObjectName(child);
            if (name != "PowerLabel" && name != "SoloPower" && name != "ChangePower") continue;
            float left = 0.0f;
            if (!ReadPhotoHeaderLeftEdge(child, parent, parentWidth, &left)) continue;
            if (!haveSibling || left < siblingLeft) { siblingLeft = left; haveSibling = true; }
        }

        // Title's own left edge, in the parent's space (same helper as the siblings).
        float titleLeft = 0.0f;
        if (!ReadPhotoHeaderLeftEdge(tr, parent, parentWidth, &titleLeft)) {
            ApplyPhotoHeaderTitleFallback(textComponent, info->designSize > 1.0f ? info->designSize : get_fontSize->Invoke<float>(textComponent));
            return;
        }

        if (!haveSibling) {
            // Sibling geometry unreadable: TMP auto-size, 50%–100% of the design size.
            ApplyPhotoHeaderTitleFallback(textComponent, design);
            return;
        }

        const float entrySize = get_fontSize->Invoke<float>(textComponent);
        const float available = siblingLeft - titleLeft - 16.0f;
        if (available <= 1.0f) {
            ApplyPhotoHeaderTitleFallback(textComponent, design);
            return;
        }

        // Keep it on one line and measure the preferred width at the design size.
        if (get_enableWordWrapping->Invoke<bool>(textComponent)) {
            set_enableWordWrapping->Invoke<void>(textComponent, false);
        }
        if (get_enableAutoSizing->Invoke<bool>(textComponent)) {
            set_enableAutoSizing->Invoke<void>(textComponent, false);
        }
        if (std::fabs(entrySize - design) > 0.01f) {
            set_fontSize->Invoke<void>(textComponent, design);
        }

        float preferredWidth = get_preferredWidth->Invoke<float>(textComponent);
        if (preferredWidth <= 1.0f) {
            ApplyPhotoHeaderTitleFallback(textComponent, design);
            return;
        }

        float scale = available / preferredWidth;
        if (scale > 1.0f) scale = 1.0f;
        if (scale < 0.5f) scale = 0.5f;
        const float newSize = design * scale;
        // The font is at the design size right now, so compare against that: the size read at
        // entry is stale (it is the fitted size of the previous run) and must not gate the set.
        set_fontSize->Invoke<void>(textComponent, newSize);
    }

    // Runs the photo-header title fit when a text hook returns, on every exit path, after the setter.
    struct PhotoHeaderTitleOnExit {
        void* self;
        ~PhotoHeaderTitleOnExit() {
            if (self) FitPhotoHeaderTitle(self);
        }
    };

    void FitFilterSheetLabel(void* textComponent) {
        auto* info = GetFilterSheetLabelInfo(textComponent);
        if (!info) return;

        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        static auto get_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMin");
        static auto get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!get_fontSize || !set_fontSize || !get_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax ||
            !get_fontSizeMax || !get_fontSizeMin ||
            !get_enableWordWrapping || !set_enableWordWrapping || !set_enableAutoSizing) return;

        if (info->designSize <= 0) {
            const float captured = get_enableAutoSizing->Invoke<bool>(textComponent)
                                       ? get_fontSizeMax->Invoke<float>(textComponent)
                                       : get_fontSize->Invoke<float>(textComponent);
            if (captured <= 1.0f) return;
            info->designSize = captured;
            static int logCount = 0;
            if (logCount < 40) {
                ++logCount;
                Log::InfoFmt("[FilterSheetLabel] %s size=%.1f", GetUnityComponentPath(textComponent).c_str(), info->designSize);
            }
        }

        const float design = info->designSize;

        if (info->isButtonLabel) ApplyFilterSheetButtonPair(textComponent);

        if (get_enableWordWrapping->Invoke<bool>(textComponent)) {
            set_enableWordWrapping->Invoke<void>(textComponent, false);
        }

        if (info->isCellLabel) {
            // Layout-driven width: TMP auto-size has nothing to shrink to, so the font size is
            // computed explicitly once the translated text is in place.
            if (get_enableAutoSizing->Invoke<bool>(textComponent)) {
                set_enableAutoSizing->Invoke<void>(textComponent, false);
            }
            if (std::fabs(get_fontSize->Invoke<float>(textComponent) - design) > 0.01f) {
                set_fontSize->Invoke<void>(textComponent, design);
            }
            return;
        }

        if (std::fabs(get_fontSizeMax->Invoke<float>(textComponent) - design) > 0.01f) {
            set_fontSizeMax->Invoke<void>(textComponent, design);
        }
        if (std::fabs(get_fontSizeMin->Invoke<float>(textComponent) - design * 0.5f) > 0.01f) {
            set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
        }
        if (!get_enableAutoSizing->Invoke<bool>(textComponent)) {
            set_enableAutoSizing->Invoke<void>(textComponent, true);
        }
    }

    // Issue #31: the Home screen Work card job-name labels ("Name" under
    // ActivityCells/.../NameBase) overflow their cards in English ("Handshake
    // Evt. Lv4" is ~340 wide at size 32 in a 170-wide box). Issue #53: on the
    // Work page the same labels (ActivityCells/{FanEvent,Promotion,Refresh})
    // still touch the 304-wide tile edges at 266, so narrow them to 240 and
    // enable TMP auto-size (min 18, max 32) so long names shrink; alignment
    // stays MidlineCenter (4098), word wrap off.
    void FitWorkCardName(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;
        if (GetUnityObjectName(textComponent) != "Name") return;
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("/ActivityCells/") == std::string::npos) return;
        if (path.find("/NameBase/Name [component=Name]") == std::string::npos) return;

        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        if (!get_enableAutoSizing || !get_fontSizeMax) return;

        ImageDebugVector2 sd{};
        if (!ReadRectTransformVec2(textComponent, true, &sd)) return;
        // Already applied (width narrowed and auto-size on at the max) → skip
        // until the game resets one of them, then re-apply.
        if (std::fabs(sd.x - 240.0f) < 0.5f && get_enableAutoSizing->Invoke<bool>(textComponent) &&
            std::fabs(get_fontSizeMax->Invoke<float>(textComponent) - 32.0f) < 0.01f) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto an_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        if (!get_transform || !get_pivot || !set_sizeDelta || !set_anchoredPosition ||
            !set_enableWordWrapping || !set_alignment || !set_fontSizeMax || !set_fontSizeMin || !set_enableAutoSizing || !an_get_text) {
            busy = false;
            return;
        }

        void* tr = get_transform->Invoke<void*>(textComponent);
        if (!tr) { busy = false; return; }
        const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr);

        ImageDebugVector2 ap{};
        if (!ReadRectTransformVec2(textComponent, false, &ap)) { busy = false; return; }

        const float targetWidth = 240.0f;
        const float centre = ap.x + sd.x * (0.5f - pivot.x);
        set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sd.y));
        set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(centre - targetWidth * (0.5f - pivot.x), ap.y));

        set_enableWordWrapping->Invoke<void>(textComponent, false);
        set_alignment->Invoke<void>(textComponent, 4098);
        set_fontSizeMax->Invoke<void>(textComponent, 32.0f);
        set_fontSizeMin->Invoke<void>(textComponent, 18.0f);
        set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            auto* nameStr = an_get_text->Invoke<Il2cppString*>(textComponent);
            std::string rawText = nameStr ? nameStr->ToString() : std::string();
            for (char& ch : rawText) if (ch == '\n') ch = ' ';
            Log::InfoFmt("[WorkTileFit] path=%s text=%s w=%.1f->%.1f",
                         path.c_str(), rawText.c_str(), sd.x, targetWidth);
        }
        busy = false;
    }

    // ── CoreFanRate label-width narrowing helper ──────────────────────────
    // Measures the widest expected value ("100.0%") instead of the current
    // value text, then shrinks the label if its right edge crosses the limit.
    // valueComponent: the CoreFanRateValue TMP_Text component.
    // labelTransform: the CoreFanRate RectTransform (label).
    // trigger: which path fired this call ("value" or "label"), for logging.
    static void NarrowCoreFanRateLabel(void* valueComponent, void* labelTransform,
                                       const char* trigger) {
        static int coreFanRateFitLogCount = 0;

        if (!valueComponent || !labelTransform) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto get_localPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});

        if (!get_transform || !get_parent || !get_rect || !get_localPosition ||
            !get_pivot || !getPreferredValues) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (method lookup failed)", trigger);
            }
            return;
        }

        void* valueTr = get_transform->Invoke<void*>(valueComponent);
        if (!valueTr) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (no valueTr)", trigger);
            }
            return;
        }

        void* parentTr = get_parent->Invoke<void*>(valueTr);
        if (!parentTr) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (no parentTr)", trigger);
            }
            return;
        }

        const auto parentRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(parentTr);
        if (parentRect.fWidth <= 1.0f) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (parentW=%.1f <= 1)", trigger, parentRect.fWidth);
            }
            return;
        }

        // Measure the widest expected value instead of the current text.
        auto* probeStr = Il2cppString::New("100.0%");
        if (!probeStr) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (null probe string)", trigger);
            }
            return;
        }
        const auto preferredVec = getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(
            valueComponent, probeStr);
        const float valueTextWidth = preferredVec.x;
        if (valueTextWidth <= 0.0f) {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP (valW=%.1f <= 0)", trigger, valueTextWidth);
            }
            return;
        }

        const auto valueLocalPos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(valueTr);
        const auto valueRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(valueTr);
        const float valueRightEdge = valueLocalPos.x + valueRect.fX + valueRect.fWidth;
        const float limit = valueRightEdge - valueTextWidth - 8.0f;

        const auto labelLocalPos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(labelTransform);
        const auto labelRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(labelTransform);
        const float labelLeft = labelLocalPos.x + labelRect.fX;
        const float labelRight = labelLeft + labelRect.fWidth;

        if (labelRight > limit + 1.0f && (limit - labelLeft) > 10.0f) {
            const float newWidth = limit - labelLeft;
            const float excess = labelRect.fWidth - newWidth;
            const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(labelTransform);

            ImageDebugVector2 sz{};
            if (ReadRectTransformVec2(labelTransform, true, &sz)) {
                sz.x -= excess;
                if (set_sizeDelta) set_sizeDelta->Invoke<void>(labelTransform, UnityResolve::UnityType::Vector2(sz.x, sz.y));
            }
            ImageDebugVector2 ap{};
            if (ReadRectTransformVec2(labelTransform, false, &ap)) {
                ap.x -= excess * pivot.x;
                if (set_anchoredPosition) set_anchoredPosition->Invoke<void>(labelTransform, UnityResolve::UnityType::Vector2(ap.x, ap.y));
            }

            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s RESIZED labelL=%.1f labelR=%.1f limit=%.1f valW=%.1f w=%.1f->%.1f",
                             trigger, labelLeft, labelRight, limit, valueTextWidth, labelRect.fWidth, newWidth);
            }
        } else {
            if (coreFanRateFitLogCount < 30) {
                ++coreFanRateFitLogCount;
                Log::InfoFmt("[WorkResultFit] kind=CoreFanRateFit trigger=%s SKIP labelL=%.1f labelR=%.1f limit=%.1f valW=%.1f",
                             trigger, labelLeft, labelRight, limit, valueTextWidth);
            }
        }
    }

    // ── Result-card vertical name fitting helper ────────────────────────────
    // Fit one AsciiNameLabel: shrink the font so the text fits the label's rect
    // width. word wrapping and auto-size are off; overflow mode 0 (Overflow).
    // Takes the label transform; the TMP_Text component is resolved here.
    static void FitOneResultCardAsciiName(void* labelTransform) {
        if (!labelTransform) return;

        static int asciiNameFitLogCount = 0;

        static auto an_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto an_Find = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "Find", {"System.String"});
        static auto an_get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto an_GetChild = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto an_getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
        static auto an_get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto an_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto an_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto an_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto an_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto an_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto an_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto an_set_overflowMode = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_overflowMode", {"TMPro.TextOverflowModes"});
        static auto an_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        static auto an_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static UnityResolve::Class* an_tmpTextClass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");

        // Component pointer -> last text we fitted (skip when unchanged).
        static std::unordered_map<void*, std::string> an_lastText{};
        // Component pointer -> design font size (first fontSize ever read, before we change it).
        static std::unordered_map<void*, float> an_designSize{};
        // Component pointer -> font size we last set (re-fit when the game resets it).
        static std::unordered_map<void*, float> an_setSize{};

        static auto an_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");

        if (!an_get_parent || !an_Find || !an_get_childCount || !an_GetChild ||
            !an_getComponent || !an_get_gameObject || !an_get_rect ||
            !an_get_text || !an_get_fontSize || !an_set_fontSize ||
            !an_set_enableWordWrapping || !an_set_enableAutoSizing ||
            !an_set_overflowMode || !an_getPreferredValues || !an_get_transform ||
            !an_get_enableAutoSizing || !an_tmpTextClass) return;

        // Get the TMP_Text component.
        void* labelGo = an_get_gameObject->Invoke<void*>(labelTransform);
        if (!labelGo) return;
        void* labelComp = an_getComponent->Invoke<void*>(labelGo, an_tmpTextClass->GetType());
        if (!labelComp || !IsNativeObjectAlive(labelComp)) return;

        // 3. Read the current text; skip if unchanged.
        auto* str = an_get_text->Invoke<Il2cppString*>(labelComp);
        if (!str) return;
        const std::string text = str->ToString();
        if (text.empty()) return;

        auto itLast = an_lastText.find(labelComp);
        const float curFs = an_get_fontSize->Invoke<float>(labelComp);
        const bool autoSize = an_get_enableAutoSizing ? an_get_enableAutoSizing->Invoke<bool>(labelComp) : false;
        if (itLast != an_lastText.end() && itLast->second == text) {
            auto itSet = an_setSize.find(labelComp);
            const float wantFs = itSet != an_setSize.end() ? itSet->second : 0.0f;
            // Skip only if the text is unchanged AND our size survived AND auto-size is still off.
            if (!autoSize && std::fabs(curFs - wantFs) <= 0.05f) return;
        }
        an_lastText[labelComp] = text;

        // 4. Design size: first fontSize ever read for this component.
        auto itDesign = an_designSize.find(labelComp);
        float design = 0.0f;
        if (itDesign == an_designSize.end()) {
            const float raw = an_get_fontSize->Invoke<float>(labelComp);
            if (raw <= 0.0f) return;
            an_designSize[labelComp] = raw;
            design = raw;
        } else {
            design = itDesign->second;
        }
        if (design <= 0.0f) return;

        // 5. Word wrap off, auto-size off, overflow = 0 (clip).
        an_set_enableWordWrapping->Invoke<void>(labelComp, false);
        an_set_enableAutoSizing->Invoke<void>(labelComp, false);
        an_set_overflowMode->Invoke<void>(labelComp, 0);

        // 6. Reset fontSize to design, then measure preferred width.
        an_set_fontSize->Invoke<void>(labelComp, design);

        const auto pref = an_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(labelComp, str);
        const auto labelRect = an_get_rect->Invoke<UnityResolve::UnityType::Rect>(labelTransform);
        // Subtract extra room because the Owned badge covers the end of the label.
        const float avail = labelRect.fWidth - 70.0f;

        if (avail <= 0.0f) return;

        float fs = design;
        if (pref.x > avail) {
            fs = design * avail / pref.x;
            const float floor_fs = design * 0.4f;
            if (fs < floor_fs) fs = floor_fs;
        }
        an_set_fontSize->Invoke<void>(labelComp, fs);
        an_setSize[labelComp] = fs;

        if (asciiNameFitLogCount < 30) {
            ++asciiNameFitLogCount;
            Log::InfoFmt("[WorkResultFit] kind=AsciiName text=%s design=%.1f pref=%.1f avail=%.1f fs=%.1f",
                         text.c_str(), design, pref.x, avail, fs);
        }
    }

    // After the EXP-gauge value text has been updated, the game has (re)written the
    // vertical idol names under each result card via a path we do not hook.
    // Walk from the gauge component up to ScreenRoot, then for every card find the
    // AsciiNameLabel TMP_Text and shrink the font so the text fits the label's
    // rect width. word wrapping and auto-size are off; overflow mode 0 (Overflow).
    static void FitResultCardAsciiNames(void* gaugeComponent) {
        if (!gaugeComponent) return;

        static auto an_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto an_Find = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "Find", {"System.String"});
        static auto an_get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto an_GetChild = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto an_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");

        if (!an_get_parent || !an_Find || !an_get_childCount || !an_GetChild ||
            !an_get_transform) return;

        // 1. Walk up from the gauge component to ScreenRoot (max 20).
        void* curTr = an_get_transform->Invoke<void*>(gaugeComponent);
        void* screenRoot = nullptr;
        for (int up = 0; up < 20 && curTr; ++up) {
            if (GetUnityObjectName(curTr) == "ScreenRoot") { screenRoot = curTr; break; }
            curTr = an_get_parent->Invoke<void*>(curTr);
        }
        if (!screenRoot) return;

        // 2. Find CharactersContainer under ScreenRoot.
        void* containerTr = an_Find->Invoke<void*>(screenRoot, Il2cppString::New("Container/CharactersContainer"));
        if (!containerTr) return;

        const int childCount = an_get_childCount->Invoke<int>(containerTr);
        if (childCount <= 0) return;

        for (int i = 0; i < childCount; ++i) {
            void* cardTr = an_GetChild->Invoke<void*>(containerTr, i);
            if (!cardTr) continue;

            // Find the AsciiNameLabel under this card.
            void* labelTr = an_Find->Invoke<void*>(cardTr, Il2cppString::New("ActivityLargeCharacterThumbnail/Button/SelectedRoot/AsciiNameLabel"));
            if (!labelTr) continue;

            FitOneResultCardAsciiName(labelTr);
        }
    }

    void FitWorkResultLabels(void* textComponent) {
        if (!textComponent) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("ActivityWindow(Clone)/") == std::string::npos || path.find("ResultScreen(Clone)/") == std::string::npos) return;

        enum LabelKind { kNone = 0, kNameLabel, kCardAmountLabel, kCoreFanRate, kGaugeValue,
                         kSatisfactionTitle, kManagerExpGain, kCoreFanRateValue };
        LabelKind kind = kNone;
        float minFactor = 0.0f;

        if (path.find("/SelectedRoot/NameLabel [component=NameLabel]") != std::string::npos) {
            kind = kNameLabel; minFactor = 0.4f;
        } else if (path.find("/SelectedRoot/Card/CardAmountLabel [component=CardAmountLabel]") != std::string::npos) {
            kind = kCardAmountLabel; minFactor = 0.4f;
        } else if (path.find("/SelectedRoot/Fan/CoreFanRate [component=CoreFanRate]") != std::string::npos) {
            kind = kCoreFanRate; minFactor = 0.5f;
        } else if (path.find("ActivityResultManagerExp/ManagerExpGauge/Gauge/GaugeValue [component=GaugeValue]") != std::string::npos) {
            kind = kGaugeValue; minFactor = 0.5f;
        } else if (path.find("ActivityResultActivityPoint/Title [component=Title]") != std::string::npos) {
            kind = kSatisfactionTitle; minFactor = 0.5f;
        } else if (path.find("ActivityResultManagerExp/ManagerPointUp [component=ManagerPointUp]") != std::string::npos) {
            kind = kManagerExpGain; minFactor = 0.0f;
        } else if (path.find("/SelectedRoot/Fan/CoreFanRateValue [component=CoreFanRateValue]") != std::string::npos) {
            kind = kCoreFanRateValue; minFactor = 0.0f;
        }
        if (kind == kNone) return;

        if (kind == kGaugeValue) FitResultCardAsciiNames(textComponent); // fit vertical names on gauge update

        // Kinds 1–4 skip when auto-sizing is on; kinds 5 and above proceed.
        if (kind <= kGaugeValue) {
            static auto get_enableAutoSizing_early = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
            if (get_enableAutoSizing_early && get_enableAutoSizing_early->Invoke<bool>(textComponent)) {
                return;
            }
        }

        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!set_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax || !get_fontSize) return;

        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto get_localPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_localPosition");
        if (!get_transform || !get_parent || !get_rect) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        static float cachedDesign[7] = {};
        float& designRef = cachedDesign[kind - 1];
        if (kind == kManagerExpGain) {
            // Kind 6 does not auto-size; just shift right so rect's right edge is 16 inside parent's right edge.
            void* tr = get_transform->Invoke<void*>(textComponent);
            if (!tr) { busy = false; return; }
            void* parentTr = get_parent->Invoke<void*>(tr);
            if (!parentTr) { busy = false; return; }

            const auto localPos = get_localPosition ? get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(tr) : UnityResolve::UnityType::Vector3{};
            if (!get_localPosition) { busy = false; return; }
            const auto labelRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(tr);
            const auto parentRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(parentTr);
            if (parentRect.fWidth <= 1.0f) { busy = false; return; }

            // Right edge of label in parent space = localPos.x + (labelRect.fX + labelRect.fWidth)
            const float labelRight = localPos.x + labelRect.fX + labelRect.fWidth;
            const float parentRight = parentRect.fX + parentRect.fWidth;
            const float targetRight = parentRight - 16.0f;
            const float dx = targetRight - labelRight;

            if (std::fabs(dx) > 1.0f && set_anchoredPosition) {
                ImageDebugVector2 ap{};
                if (ReadRectTransformVec2(textComponent, false, &ap)) {
                    const float oldApX = ap.x;
                    ap.x += dx;
                    set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x, ap.y));

                    static int expGainLogCount = 0;
                    if (expGainLogCount < 10) {
                        ++expGainLogCount;
                        Log::InfoFmt("[WorkResultFit] kind=ManagerExpGain apX=%.1f->%.1f parentW=%.1f path=%s",
                                     oldApX, ap.x, parentRect.fWidth, path.c_str());
                    }
                }
            }

            // Vertical centering: raise the text so its centre lines up with the
            // "Manager" heading (Title, a child of the sibling ManagerExpGauge).
            static auto get_childCount_meg = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
            static auto get_child_meg = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
            static int expGainVLogCount = 0;

            bool titleFound = false;
            float titleCenterY = 0.0f;
            if (get_localPosition && get_childCount_meg && get_child_meg) {
                const int childCount = get_childCount_meg->Invoke<int>(parentTr);
                void* gaugeTr = nullptr;
                for (int i = 0; i < childCount; ++i) {
                    void* childTr = get_child_meg->Invoke<void*>(parentTr, i);
                    if (!childTr) continue;
                    if (GetUnityObjectName(childTr) == "ManagerExpGauge") { gaugeTr = childTr; break; }
                }
                if (gaugeTr) {
                    const int gaugeChildCount = get_childCount_meg->Invoke<int>(gaugeTr);
                    void* titleTr = nullptr;
                    for (int i = 0; i < gaugeChildCount; ++i) {
                        void* childTr = get_child_meg->Invoke<void*>(gaugeTr, i);
                        if (!childTr) continue;
                        if (GetUnityObjectName(childTr) == "Title") { titleTr = childTr; break; }
                    }
                    if (titleTr) {
                        const auto gaugePos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(gaugeTr);
                        const auto titlePos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(titleTr);
                        const auto titleRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(titleTr);
                        titleCenterY = gaugePos.y + titlePos.y + titleRect.fY + titleRect.fHeight / 2.0f;
                        titleFound = true;
                    }
                }
            }

            if (titleFound) {
                const float currentY = localPos.y + labelRect.fY + labelRect.fHeight / 2.0f;
                const float dy = titleCenterY - currentY;
                if (std::fabs(dy) > 1.0f && set_anchoredPosition) {
                    ImageDebugVector2 ap{};
                    if (ReadRectTransformVec2(textComponent, false, &ap)) {
                        ap.y += dy;
                        set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x, ap.y));
                        if (expGainVLogCount < 10) {
                            ++expGainVLogCount;
                            Log::InfoFmt("[WorkResultFit] kind=ManagerExpGain vCenter dy=%.1f targetY=%.1f currentY=%.1f path=%s",
                                         dy, titleCenterY, currentY, path.c_str());
                        }
                    }
                }
            }

            // Set text to vertical middle alignment (0x200)
            static auto get_alignment_meg = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_alignment");
            static auto set_alignment_meg = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
            if (get_alignment_meg && set_alignment_meg) {
                const int oldAlignment = get_alignment_meg->Invoke<int>(textComponent);
                const int newAlignment = (oldAlignment & 0xFF) | 0x200;
                if (oldAlignment != newAlignment) {
                    if (expGainVLogCount < 10) {
                        ++expGainVLogCount;
                        Log::InfoFmt("[WorkResultFit] kind=ManagerExpGain alignment old=0x%X new=0x%X path=%s",
                                     oldAlignment, newAlignment, path.c_str());
                    }
                    set_alignment_meg->Invoke<void>(textComponent, newAlignment);
                }
            }

            busy = false;
            return;
        }

        if (kind == kCoreFanRateValue) {
            static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
            static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
            if (!get_childCount || !get_child) { busy = false; return; }

            void* tr = get_transform->Invoke<void*>(textComponent);
            if (!tr) { busy = false; return; }
            void* parentTr = get_parent->Invoke<void*>(tr);
            if (!parentTr) { busy = false; return; }

            const int childCount = get_childCount->Invoke<int>(parentTr);
            void* labelTr = nullptr;
            for (int i = 0; i < childCount; ++i) {
                void* childTr = get_child->Invoke<void*>(parentTr, i);
                if (!childTr) continue;
                if (GetUnityObjectName(childTr) == "CoreFanRate") { labelTr = childTr; break; }
            }
            if (!labelTr) { busy = false; return; }

            NarrowCoreFanRateLabel(textComponent, labelTr, "value");
            busy = false;
            return;
        }

        if (designRef <= 0.0f) {
            float raw;
            if (kind == kSatisfactionTitle) {
                // When auto-sizing is on, fontSize may already be shrunk; use fontSizeMax instead.
                static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
                static auto get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
                bool autoSizingOn = get_enableAutoSizing && get_enableAutoSizing->Invoke<bool>(textComponent);
                if (autoSizingOn && get_fontSizeMax) {
                    raw = get_fontSizeMax->Invoke<float>(textComponent);
                } else {
                    raw = get_fontSize->Invoke<float>(textComponent);
                }
            } else {
                raw = get_fontSize->Invoke<float>(textComponent);
            }
            if (raw > 0.0f) designRef = raw;
        }
        if (designRef <= 0.0f) { busy = false; return; }

        if (kind == kSatisfactionTitle) {
            // Kind 5: grow the title up to the score value's left edge (minus 16 units);
            // fall back to the 40%-of-parent cap when Point is missing or the width is tiny.
            void* tr = get_transform->Invoke<void*>(textComponent);
            if (!tr) { busy = false; return; }
            void* parentTr = get_parent->Invoke<void*>(tr);
            if (!parentTr) { busy = false; return; }

            const auto parentRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(parentTr);
            if (parentRect.fWidth <= 1.0f) { busy = false; return; }

            const auto labelRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(tr);

            static auto get_childCount_sat = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
            static auto get_child_sat = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
            static int satisfactionTitleLogCount = 0;

            float pointLeft = -1.0f;
            float desiredWidth = -1.0f;
            bool pointFound = false;
            float pointCenterY = -1.0f;
            bool pointCenterFound = false;
            const float titleCenterY = labelRect.fY + labelRect.fHeight / 2.0f + (get_localPosition ? get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(tr).y : 0.0f);
            const float titleLeft = labelRect.fX + (get_localPosition ? get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(tr).x : 0.0f);

            if (get_localPosition && get_childCount_sat && get_child_sat) {
                const int childCount = get_childCount_sat->Invoke<int>(parentTr);
                for (int i = 0; i < childCount; ++i) {
                    void* childTr = get_child_sat->Invoke<void*>(parentTr, i);
                    if (!childTr) continue;
                    if (GetUnityObjectName(childTr) == "Point") {
                        const auto pointPos = get_localPosition->Invoke<UnityResolve::UnityType::Vector3>(childTr);
                        const auto pointRect = get_rect->Invoke<UnityResolve::UnityType::Rect>(childTr);
                        pointLeft = pointPos.x + pointRect.fX;
                        pointCenterY = pointPos.y + pointRect.fY + pointRect.fHeight / 2.0f;
                        pointCenterFound = true;
                        desiredWidth = pointLeft - 16.0f - titleLeft;
                        pointFound = desiredWidth > 40.0f;
                        break;
                    }
                }
            }

            if (pointFound && std::fabs(desiredWidth - labelRect.fWidth) > 1.0f) {
                const float delta = desiredWidth - labelRect.fWidth;
                const auto pivot = get_pivot ? get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr) : UnityResolve::UnityType::Vector2{0.5f, 0.5f};

                ImageDebugVector2 sz{};
                if (ReadRectTransformVec2(textComponent, true, &sz)) {
                    sz.x += delta;
                    if (set_sizeDelta) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(sz.x, sz.y));
                }
                ImageDebugVector2 ap{};
                if (ReadRectTransformVec2(textComponent, false, &ap)) {
                    ap.x += delta * pivot.x;
                    if (set_anchoredPosition) set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x, ap.y));
                }
                if (satisfactionTitleLogCount < 20) {
                    ++satisfactionTitleLogCount;
                    Log::InfoFmt("[WorkResultFit] kind=SatisfactionTitle w=%.1f->%.1f pointLeft=%.1f titleLeft=%.1f path=%s",
                                 labelRect.fWidth, labelRect.fWidth + delta, pointLeft, titleLeft, path.c_str());
                }
            } else if (!pointFound) {
                // Fallback: cap rect width to 40% of parent's rect width (only when Point is not usable).
                const float maxAllowed = parentRect.fWidth * 0.4f;
                if (labelRect.fWidth > maxAllowed + 1.0f) {
                    const float excess = labelRect.fWidth - maxAllowed;
                    const auto pivot = get_pivot ? get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr) : UnityResolve::UnityType::Vector2{0.5f, 0.5f};

                    ImageDebugVector2 sz{};
                    if (ReadRectTransformVec2(textComponent, true, &sz)) {
                        sz.x -= excess;
                        if (set_sizeDelta) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(sz.x, sz.y));
                    }
                    ImageDebugVector2 ap{};
                    if (ReadRectTransformVec2(textComponent, false, &ap)) {
                        ap.x -= excess * pivot.x;
                        if (set_anchoredPosition) set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x, ap.y));
                    }
                    if (satisfactionTitleLogCount < 20) {
                        ++satisfactionTitleLogCount;
                        Log::InfoFmt("[WorkResultFit] kind=SatisfactionTitle w=%.1f->%.1f pointLeft=%.1f titleLeft=%.1f path=%s",
                                     labelRect.fWidth, labelRect.fWidth - excess, -1.0f, titleLeft, path.c_str());
                    }
                }
            }

            // Vertical centering against Point's vertical center
            if (pointCenterFound && std::fabs(pointCenterY - titleCenterY) > 1.0f) {
                const float dy = pointCenterY - titleCenterY;
                ImageDebugVector2 ap{};
                if (ReadRectTransformVec2(textComponent, false, &ap)) {
                    ap.y += dy;
                    if (set_anchoredPosition) set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(ap.x, ap.y));
                    if (satisfactionTitleLogCount < 20) {
                        ++satisfactionTitleLogCount;
                        Log::InfoFmt("[WorkResultFit] kind=SatisfactionTitle vCenter dy=%.1f pointCenterY=%.1f titleCenterY=%.1f path=%s",
                                     dy, pointCenterY, titleCenterY, path.c_str());
                    }
                }
            }

            // Set text to vertical middle alignment (0x200)
            static auto get_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_alignment");
            static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
            if (get_alignment && set_alignment) {
                const int oldAlignment = get_alignment->Invoke<int>(textComponent);
                const int newAlignment = (oldAlignment & 0xFF) | 0x200;
                if (oldAlignment != newAlignment) {
                    if (satisfactionTitleLogCount < 20) {
                        ++satisfactionTitleLogCount;
                        Log::InfoFmt("[WorkResultFit] kind=SatisfactionTitle alignment old=0x%X new=0x%X path=%s",
                                     oldAlignment, newAlignment, path.c_str());
                    }
                    set_alignment->Invoke<void>(textComponent, newAlignment);
                }
            }
        }

        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, false);
        set_fontSizeMax->Invoke<void>(textComponent, designRef);
        set_fontSizeMin->Invoke<void>(textComponent, designRef * minFactor);
        set_enableAutoSizing->Invoke<void>(textComponent, true);

        const char* kindNames[] = {"", "NameLabel", "CardAmountLabel", "CoreFanRate", "GaugeValue",
                                   "SatisfactionTitle", "ManagerExpGain", "CoreFanRateValue"};
        Log::InfoFmt("[WorkResultFit] kind=%s design=%.2f path=%s",
                     kindNames[kind], designRef, path.c_str());

        busy = false;
    }

    // Shrink the "Quality~145" label on photo recipe reward thumbnails so the
    // text fits inside its own thumbnail instead of spilling over the neighbour.
    static void FitRewardQualityLabel(void* textComponent, const std::string& text) {
        if (!textComponent || text.empty()) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("ActivityResultRewards/Rewards/") == std::string::npos ||
            path.find("/ViewContent/Quality [component=Quality]") == std::string::npos) return;

        static auto rq_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto rq_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto rq_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto rq_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto rq_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto rq_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto rq_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto rq_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        if (!rq_get_parent || !rq_get_transform || !rq_get_rect ||
            !rq_get_fontSize || !rq_set_fontSize || !rq_set_enableWordWrapping ||
            !rq_set_enableAutoSizing || !rq_getPreferredValues) return;

        static thread_local bool busy = false;
        if (busy) return;

        // Available width: walk up from the label's parent; ignore any rect
        // before FrontRoot. At FrontRoot accept width > 1 or keep walking up
        // to ButtonScaleRoot (inclusive). Scale assumed 1.
        float width = 0.0f;
        void* curTr = rq_get_parent->Invoke<void*>(rq_get_transform->Invoke<void*>(textComponent));
        bool passedFrontRoot = false;
        for (int up = 0; up < 6 && curTr; ++up) {
            const std::string name = GetUnityObjectName(curTr);
            const auto rect = rq_get_rect->Invoke<UnityResolve::UnityType::Rect>(curTr);
            if (name == "FrontRoot") {
                passedFrontRoot = true;
                if (rect.fWidth > 1.0f) { width = rect.fWidth; break; }
            } else if (passedFrontRoot && rect.fWidth > 1.0f) {
                width = rect.fWidth; break;
            } else if (name == "ButtonScaleRoot") {
                return; // no usable width found
            }
            curTr = rq_get_parent->Invoke<void*>(curTr);
        }
        if (width <= 1.0f) return;
        const float avail = width * 0.9f;

        busy = true;

        // Design size: first positive font size ever read for this label kind
        // (thumbnails are pooled, so a reused label may already be shrunk).
        static float design = 0.0f;
        if (design <= 0.0f) {
            const float raw = rq_get_fontSize->Invoke<float>(textComponent);
            if (raw <= 0.0f) { busy = false; return; }
            design = raw;
        }

        rq_set_enableAutoSizing->Invoke<void>(textComponent, false);
        rq_set_enableWordWrapping->Invoke<void>(textComponent, false);
        rq_set_fontSize->Invoke<void>(textComponent, design);

        const auto pref = rq_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(textComponent, Il2cppString::New(text));

        float fs = design;
        if (pref.x > avail && pref.x > 0.0f) {
            fs = design * avail / pref.x;
            const float floor_fs = design * 0.5f;
            if (fs < floor_fs) fs = floor_fs;
        }
        rq_set_fontSize->Invoke<void>(textComponent, fs);

        static int rqLogCount = 0;
        if (rqLogCount < 10) {
            ++rqLogCount;
            Log::InfoFmt("[WorkResultFit] kind=RewardQuality text=%s design=%.1f pref=%.1f avail=%.1f fs=%.1f path=%s",
                         text.c_str(), design, pref.x, avail, fs, path.c_str());
        }

        busy = false;
    }

    // ── Work idol selection page: make English labels fit ──────────────────
    // Handles the selection-page labels (paths under "/ActivityCharacterSelectCommonUI/";
    // component paths are truncated to 12 levels, so we do not require anything
    // further up the path):
    //   a) CoreFanRateValue: narrow the sibling CoreFanRate label like the
    //      result screen, then fit every card's vertical name.
    //   b) LevelValue / SelectedLabel: fit every card's vertical name.
    //   c) CardAmountLabel: word wrap off + TMP auto-size on (max = design,
    //      min = 0.4 x design).
    //   d) DisabledRoot/OrangeLabel/Label: font shrinking like FitRewardQualityLabel
    //      (floor 0.5 x design), available width 0.85 x ActivityCharacterCell(Clone)
    //      rect width.
    static void FitWorkSelectLabels(void* textComponent, const std::string& text) {
        if (!textComponent || text.empty()) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("/ActivityCharacterSelectCommonUI/") == std::string::npos) return;

        enum Kind { kNone = 0, kFanRateValue, kLevelValue, kSelectedLabel, kCardAmount, kOrangeLabel };
        Kind kind = kNone;
        if (path.find("/SelectedRoot/Fan/CoreFanRateValue [component=CoreFanRateValue]") != std::string::npos) {
            kind = kFanRateValue;
        } else if (path.find("/SelectedRoot/LevelValue [component=LevelValue]") != std::string::npos) {
            kind = kLevelValue;
        } else if (path.find("/SelectedRoot/SelectedLabel [component=SelectedLabel]") != std::string::npos) {
            kind = kSelectedLabel;
        } else if (path.find("/SelectedRoot/Card/CardAmountLabel [component=CardAmountLabel]") != std::string::npos) {
            kind = kCardAmount;
        } else if (path.find("/ActivityCharacterCell(Clone)/DisabledRoot/OrangeLabel/Label [component=Label]") != std::string::npos) {
            kind = kOrangeLabel;
        }
        if (kind == kNone) return;

        static auto ws_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto ws_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto ws_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto ws_get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto ws_GetChild = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto ws_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto ws_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto ws_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto ws_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto ws_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto ws_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto ws_get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        static auto ws_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto ws_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto ws_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        static auto ws_Find = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "Find", {"System.String"});
        if (!ws_get_transform || !ws_get_parent || !ws_get_rect ||
            !ws_get_childCount || !ws_GetChild || !ws_get_text ||
            !ws_get_fontSize || !ws_set_fontSize || !ws_set_enableWordWrapping ||
            !ws_set_enableAutoSizing || !ws_get_enableAutoSizing ||
            !ws_get_fontSizeMax || !ws_set_fontSizeMax || !ws_set_fontSizeMin ||
            !ws_getPreferredValues || !ws_Find) return;

        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        // Fit every card's vertical name: walk up to ActivityCharacterSelectCommonUI
        // (max 20 levels), find Fullscreen/ActivityCharacterSelectCommonUpper/
        // SelectedCharacterList, and fit each child's Button/SelectedRoot/AsciiNameLabel.
        auto fitAllAsciiNames = [&](void* labelTr) {
            void* curTr = labelTr;
            void* screenTr = nullptr;
            for (int up = 0; up < 20 && curTr; ++up) {
                if (GetUnityObjectName(curTr) == "ActivityCharacterSelectCommonUI") { screenTr = curTr; break; }
                curTr = ws_get_parent->Invoke<void*>(curTr);
            }
            if (!screenTr) return;

            void* listTr = ws_Find->Invoke<void*>(screenTr,
                Il2cppString::New("Fullscreen/ActivityCharacterSelectCommonUpper/SelectedCharacterList"));
            if (!listTr) return;

            const int childCount = ws_get_childCount->Invoke<int>(listTr);
            for (int i = 0; i < childCount; ++i) {
                void* cardTr = ws_GetChild->Invoke<void*>(listTr, i);
                if (!cardTr) continue;
                void* nameTr = ws_Find->Invoke<void*>(cardTr,
                    Il2cppString::New("Button/SelectedRoot/AsciiNameLabel"));
                if (!nameTr) continue;
                FitOneResultCardAsciiName(nameTr);
            }
        };

        if (kind == kFanRateValue || kind == kLevelValue || kind == kSelectedLabel) {
            void* tr = ws_get_transform->Invoke<void*>(textComponent);
            if (!tr) { busy = false; return; }
            void* parentTr = ws_get_parent->Invoke<void*>(tr);
            if (!parentTr) { busy = false; return; }

            if (kind == kFanRateValue) {
                // Find the sibling named CoreFanRate and narrow it like the result screen.
                const int childCount = ws_get_childCount->Invoke<int>(parentTr);
                void* fanRateTr = nullptr;
                for (int i = 0; i < childCount; ++i) {
                    void* childTr = ws_GetChild->Invoke<void*>(parentTr, i);
                    if (!childTr) continue;
                    if (GetUnityObjectName(childTr) == "CoreFanRate") { fanRateTr = childTr; break; }
                }
                if (fanRateTr) {
                    NarrowCoreFanRateLabel(textComponent, fanRateTr, "select");

                    // Turn word wrapping off + TMP auto-size on for the sibling CoreFanRate.
                    static auto ws_get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
                    static auto ws_getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
                    static auto ws_get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
                    static auto ws_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
                    static auto ws_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
                    static auto ws_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
                    static auto ws_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
                    static auto ws_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
                    static UnityResolve::Class* ws_tmpTextClass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");

                    static float coreFanRateDesign = 0.0f;
                    static int coreFanRateLogCount = 0;

                    if (ws_get_gameObject && ws_getComponent && ws_tmpTextClass) {
                        void* fanRateGo = ws_get_gameObject->Invoke<void*>(fanRateTr);
                        if (fanRateGo) {
                            void* fanRateComp = ws_getComponent->Invoke<void*>(fanRateGo, ws_tmpTextClass->GetType());
                            if (fanRateComp && IsNativeObjectAlive(fanRateComp)) {
                                if (ws_get_enableAutoSizing && ws_get_fontSizeMax && ws_set_fontSizeMax && ws_set_fontSizeMin && ws_set_enableAutoSizing && ws_set_enableWordWrapping) {
                                    if (coreFanRateDesign <= 0.0f) {
                                        const bool autoSizingOn = ws_get_enableAutoSizing->Invoke<bool>(fanRateComp);
                                        if (autoSizingOn) {
                                            coreFanRateDesign = ws_get_fontSizeMax->Invoke<float>(fanRateComp);
                                        } else {
                                            coreFanRateDesign = ws_get_fontSize->Invoke<float>(fanRateComp);
                                        }
                                    }
                                    if (coreFanRateDesign > 0.0f) {
                                        ws_set_enableWordWrapping->Invoke<void>(fanRateComp, false);
                                        ws_set_fontSizeMax->Invoke<void>(fanRateComp, coreFanRateDesign);
                                        ws_set_fontSizeMin->Invoke<void>(fanRateComp, coreFanRateDesign * 0.5f);
                                        ws_set_enableAutoSizing->Invoke<void>(fanRateComp, true);

                                        if (coreFanRateLogCount < 10) {
                                            ++coreFanRateLogCount;
                                            UnityResolve::UnityType::Rect fanRateRect{};
                                            if (ws_get_rect) fanRateRect = ws_get_rect->Invoke<UnityResolve::UnityType::Rect>(fanRateTr);
                                            Log::InfoFmt("[WorkSelectFit] kind=CoreFanRate boxW=%.1f design=%.1f",
                                                         fanRateRect.fWidth, coreFanRateDesign);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            fitAllAsciiNames(tr);
            busy = false;
            return;
        }

        if (kind == kCardAmount) {
            // Word wrap off + TMP auto-size on: max = design size, min = 0.4 x design.
            // Design size: fontSizeMax if auto-size is already on, else fontSize,
            // read once and cached for this label kind.
            static float cardAmountDesign = 0.0f;
            if (cardAmountDesign <= 0.0f) {
                const bool autoSizingOn = ws_get_enableAutoSizing->Invoke<bool>(textComponent);
                float raw;
                if (autoSizingOn && ws_get_fontSizeMax) {
                    raw = ws_get_fontSizeMax->Invoke<float>(textComponent);
                } else {
                    raw = ws_get_fontSize->Invoke<float>(textComponent);
                }
                if (raw <= 0.0f) { busy = false; return; }
                cardAmountDesign = raw;
            }

            ws_set_enableWordWrapping->Invoke<void>(textComponent, false);
            ws_set_fontSizeMax->Invoke<void>(textComponent, cardAmountDesign);
            ws_set_fontSizeMin->Invoke<void>(textComponent, cardAmountDesign * 0.4f);
            ws_set_enableAutoSizing->Invoke<void>(textComponent, true);

            static int wsCardAmountLogCount = 0;
            if (wsCardAmountLogCount < 10) {
                ++wsCardAmountLogCount;
                void* tr = ws_get_transform->Invoke<void*>(textComponent);
                UnityResolve::UnityType::Rect labelRect{};
                UnityResolve::UnityType::Rect parentRect{};
                if (tr) {
                    labelRect = ws_get_rect->Invoke<UnityResolve::UnityType::Rect>(tr);
                    void* parentTr = ws_get_parent->Invoke<void*>(tr);
                    if (parentTr) parentRect = ws_get_rect->Invoke<UnityResolve::UnityType::Rect>(parentTr);
                }
                Log::InfoFmt("[WorkSelectFit] kind=CardAmountLabel labelW=%.1f labelH=%.1f parentW=%.1f parentH=%.1f design=%.1f",
                             labelRect.fWidth, labelRect.fHeight, parentRect.fWidth, parentRect.fHeight, cardAmountDesign);
            }

            busy = false;
            return;
        }

        // kOrangeLabel: shrink like FitRewardQualityLabel; available width is
        // 0.85 x ActivityCharacterCell(Clone) rect width (at most 6 levels up).
        void* tr = ws_get_transform->Invoke<void*>(textComponent);
        if (!tr) { busy = false; return; }
        void* parentTr = ws_get_parent->Invoke<void*>(tr);
        if (!parentTr) { busy = false; return; }

        void* cellTr = nullptr;
        void* curTr = parentTr;
        for (int up = 0; up < 6 && curTr; ++up) {
            if (GetUnityObjectName(curTr) == "ActivityCharacterCell(Clone)") { cellTr = curTr; break; }
            curTr = ws_get_parent->Invoke<void*>(curTr);
        }
        if (!cellTr) { busy = false; return; }
        const auto cellRect = ws_get_rect->Invoke<UnityResolve::UnityType::Rect>(cellTr);
        if (cellRect.fWidth <= 1.0f) { busy = false; return; }
        const float avail = cellRect.fWidth * 0.85f;

        // Design size: first positive font size ever read for this label kind.
        static float orangeLabelDesign = 0.0f;
        if (orangeLabelDesign <= 0.0f) {
            const float raw = ws_get_fontSize->Invoke<float>(textComponent);
            if (raw <= 0.0f) { busy = false; return; }
            orangeLabelDesign = raw;
        }

        ws_set_enableAutoSizing->Invoke<void>(textComponent, false);
        ws_set_enableWordWrapping->Invoke<void>(textComponent, false);
        ws_set_fontSize->Invoke<void>(textComponent, orangeLabelDesign);

        const auto pref = ws_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(textComponent, Il2cppString::New(text));

        float fs = orangeLabelDesign;
        if (pref.x > avail && pref.x > 0.0f) {
            fs = orangeLabelDesign * avail / pref.x;
            const float floor_fs = orangeLabelDesign * 0.5f;
            if (fs < floor_fs) fs = floor_fs;
        }
        ws_set_fontSize->Invoke<void>(textComponent, fs);

        static int wsOrangeLabelLogCount = 0;
        if (wsOrangeLabelLogCount < 10) {
            ++wsOrangeLabelLogCount;
            Log::InfoFmt("[WorkSelectFit] kind=OrangeLabel text=%s design=%.1f pref=%.1f avail=%.1f fs=%.1f",
                         text.c_str(), orangeLabelDesign, pref.x, avail, fs);
        }

        busy = false;
    }

    // Set while FitStoryHashtagRow measures/restores the hashtag font sizes;
    // GetPreferredValues re-enters the TMP text hooks (see TMP_Text_PopulateTextBackingArray),
    // which must pass straight through to the originals while it is set.
    static thread_local bool storyHashtagMeasuring = false;

    // Story episode selector: each card lists the episode's characters as a row of
    // "#Name" hashtags under CharacterNames (a horizontal layout). The English
    // hashtags are wider than the card and run into the next card (#39). Whenever
    // one of them is set, rescale the whole row from the cached design font sizes
    // so the sum of preferred widths fits the available width.
    void FitStoryHashtagRow(void* textComponent, const std::string& text) {
        if (storyHashtagMeasuring) return;
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a stale
        // pointer may belong to a different screen now (same rule as the other fits).
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("EpisodeSlideList/") == std::string::npos ||
            path.find("/CharacterNames/SolisText") == std::string::npos) return;

        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);
        ScopedThreadFlag measureGuard(storyHashtagMeasuring);

        static auto sh_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto sh_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto sh_get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto sh_GetChild = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto sh_getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
        static auto sh_get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto sh_get_activeSelf = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeSelf");
        static auto sh_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto sh_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto sh_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto sh_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        static auto sh_get_tmpTextClass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");
        if (!sh_get_transform || !sh_get_parent || !sh_get_childCount || !sh_GetChild ||
            !sh_getComponent || !sh_get_gameObject || !sh_get_activeSelf || !sh_get_rect ||
            !sh_get_fontSize || !sh_set_fontSize || !sh_getPreferredValues ||
            !sh_get_tmpTextClass) return;

        // The row is the parent CharacterNames transform of this hashtag.
        void* tr = sh_get_transform->Invoke<void*>(textComponent);
        if (!tr) return;
        void* rowTr = sh_get_parent->Invoke<void*>(tr);
        if (!rowTr || !IsNativeObjectAlive(rowTr)) return;
        if (GetUnityObjectName(rowTr) != "CharacterNames") return;
        // CharacterNames may carry a ContentSizeFitter, so its own rect width can
        // grow with its content; cap it by the parent ("Content") width.
        const float rowWidth = sh_get_rect->Invoke<UnityResolve::UnityType::Rect>(rowTr).fWidth;
        void* parentTr = sh_get_parent->Invoke<void*>(rowTr);
        float parentWidth = 0.0f;
        if (parentTr && IsNativeObjectAlive(parentTr)) {
            parentWidth = sh_get_rect->Invoke<UnityResolve::UnityType::Rect>(parentTr).fWidth;
        }
        const float avail = (parentWidth > 1.0f) ? std::min(rowWidth, parentWidth) : rowWidth;
        if (avail <= 1.0f) return;

        // Collect the active hashtag children of the row, in hierarchy order.
        std::vector<void*> children;
        const int childCount = sh_get_childCount->Invoke<int>(rowTr);
        for (int i = 0; i < childCount && i < 32; ++i) {
            void* childTr = sh_GetChild->Invoke<void*>(rowTr, i);
            if (!childTr || !IsNativeObjectAlive(childTr)) continue;
            // Skip inactive children: the game toggles name labels per card.
            if (sh_get_activeSelf) {
                void* go = sh_get_gameObject->Invoke<void*>(childTr);
                if (go && IsNativeObjectAlive(go) && !sh_get_activeSelf->Invoke<bool>(go)) continue;
            }
            children.push_back(childTr);
        }
        if (children.empty()) return;

        // Per-child design font size. The current fontSize is validated against the
        // recorded applied size: a mismatch (or no record) means the game reset the
        // label or reused the pooled cell, so the current size IS the design size.
        // Otherwise keep the cached design size -- never re-shrink on later passes.
        struct HashtagInfo { bool seen = false; float designSize = 0.0f; float appliedSize = 0.0f; };
        static std::unordered_map<void*, HashtagInfo> sh_info{};
        const int n = static_cast<int>(children.size());
        std::vector<void*> comps;
        comps.reserve(n);
        for (void* childTr : children) {
            void* go = sh_get_gameObject->Invoke<void*>(childTr);
            if (!go || !IsNativeObjectAlive(go)) continue;
            void* comp = sh_getComponent->Invoke<void*>(go, sh_get_tmpTextClass->GetType());
            if (!comp || !IsNativeObjectAlive(comp)) continue;
            auto& info = sh_info[comp];
            const float current = sh_get_fontSize->Invoke<float>(comp);
            if (current <= 0.0f) continue;
            if (!info.seen || std::fabs(current - info.appliedSize) > 0.01f) {
                // Fresh, or the game reset/reused the label: the current font size
                // is the design size.
                info.seen = true;
                info.designSize = current;
            } else if (comp != textComponent) {
                // A cached child that is not the one being set: only classify it as
                // a hashtag when its current path verifies it, else the row state
                // is indeterminate.
                const std::string childPath = GetUnityComponentPath(comp);
                if (childPath.find("EpisodeSlideList/") == std::string::npos ||
                    childPath.find("/CharacterNames/SolisText") == std::string::npos) continue;
            }
            if (info.designSize <= 0.0f) continue;
            comps.push_back(comp);
        }
        if (comps.empty()) return;

        // Preferred widths at the design size. Measure first; apply the sizes to
        // every child only in the final loop, so a row is never left half-restored.
        // Auto-sizing and word wrapping are off while measuring so GetPreferredValues
        // reports the raw single-line width (same helpers as FitRewardQualityLabel).
        static auto sh_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto sh_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto sh_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (sh_set_enableAutoSizing) sh_set_enableAutoSizing->Invoke<void>(textComponent, false);
        if (sh_set_enableWordWrapping) sh_set_enableWordWrapping->Invoke<void>(textComponent, false);
        std::vector<float> prefs(comps.size(), 0.0f);
        for (size_t i = 0; i < comps.size(); ++i) {
            if (sh_set_enableAutoSizing) sh_set_enableAutoSizing->Invoke<void>(comps[i], false);
            if (sh_set_enableWordWrapping) sh_set_enableWordWrapping->Invoke<void>(comps[i], false);
            sh_set_fontSize->Invoke<void>(comps[i], sh_info[comps[i]].designSize);
            Il2cppString* str = nullptr;
            if (comps[i] == textComponent) {
                str = Il2cppString::New(text);
            } else {
                str = sh_get_text->Invoke<Il2cppString*>(comps[i]);
            }
            if (str) {
                const auto pref = sh_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(comps[i], str);
                if (pref.x >= 0.0f) prefs[i] = pref.x;
            }
            // A null string or a negative width counts as width 0; the child is
            // still sized, and the row is never abandoned half-restored.
        }
        float prefSum = 0.0f;
        for (float p : prefs) prefSum += p;

        // Fixed cost from the row's HorizontalLayoutGroup: spacing between the
        // children and left/right padding do not scale with the font size.
        static auto sh_get_spacing = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "HorizontalOrVerticalLayoutGroup", "get_spacing");
        static auto sh_get_padding = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "LayoutGroup", "get_padding");
        static auto sh_get_layoutClass = Il2cppUtils::GetClass("UnityEngine.UI.dll", "UnityEngine.UI", "HorizontalLayoutGroup");
        static auto sh_get_rectOffset_left = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectOffset", "get_left");
        static auto sh_get_rectOffset_right = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectOffset", "get_right");
        // The spacing/padding getters live on the row's HorizontalLayoutGroup
        // component, not on its Transform.
        void* layoutComp = nullptr;
        if (sh_getComponent && sh_get_layoutClass && sh_get_gameObject) {
            void* rowGo = sh_get_gameObject->Invoke<void*>(rowTr);
            if (rowGo && IsNativeObjectAlive(rowGo)) {
                layoutComp = sh_getComponent->Invoke<void*>(rowGo, sh_get_layoutClass->GetType());
                if (!layoutComp || !IsNativeObjectAlive(layoutComp)) layoutComp = nullptr;
            }
        }
        float spacing = 0.0f;
        if (sh_get_spacing && layoutComp) spacing = sh_get_spacing->Invoke<float>(layoutComp);
        int padL = 0;
        int padR = 0;
        if (sh_get_padding && layoutComp) {
            if (const auto pad = sh_get_padding->Invoke<void*>(layoutComp)) {
                if (sh_get_rectOffset_left) padL = sh_get_rectOffset_left->Invoke<int>(pad);
                if (sh_get_rectOffset_right) padR = sh_get_rectOffset_right->Invoke<int>(pad);
            }
        }
        const float gapSum = spacing * static_cast<float>(n - 1) + static_cast<float>(padL + padR);

        // One uniform scale for the whole row; floor at 60% of the design size.
        // required = prefSum + spacing*(n-1) + padL + padR; the fixed cost does not
        // scale, so scale = (avail - gapSum) / prefSum when the row overflows.
        float scale = 1.0f;
        if (prefSum > 0.0f && prefSum + gapSum > avail) {
            const float denom = prefSum;
            scale = (avail - gapSum) / denom;
            const float floorScale = 0.6f;
            if (scale < floorScale) scale = floorScale;
        }
        for (size_t i = 0; i < comps.size(); ++i) {
            const float applied = sh_info[comps[i]].designSize * scale;
            sh_set_fontSize->Invoke<void>(comps[i], applied);
            sh_info[comps[i]].appliedSize = applied;
        }

        static int storyHashtagFitLogCount = 0;
        if (storyHashtagFitLogCount < 40 &&
            (std::fabs(scale - 1.0f) > 0.01f || storyHashtagFitLogCount == 0)) {
            Log::InfoFmt("[StoryHashtagFit] n=%d sum=%.1f row=%.1f parent=%.1f avail=%.1f scale=%.3f sp=%.1f",
                         n, prefSum, rowWidth, parentWidth, avail, scale, spacing);
            ++storyHashtagFitLogCount;
        }
    }

    // Set while FitStoryChapterRow measures/restores the chapter-number font size;
    // GetPreferredValues re-enters the TMP text hooks, which must pass straight
    // through to the originals while it is set (same rule as storyHashtagMeasuring).
    static thread_local bool storyChapterMeasuring = false;

    // Story chapter list rows (path "ChapterListCell(Clone)/StoryChapter/Block/"):
    // StoryChapterNumber (design font 88) sits at x=8 and StoryChapterName at
    // x=180, so a long English number ("Chapter 3", preferred width ~483 at 88)
    // overdraws the name (#38). Whenever either label is set, if the name's
    // effective text is non-empty, shrink the number's font size so its preferred
    // width fits the gap left before the name (minus a 12px margin); if the name
    // is empty (main story list), restore the design size. StoryChapterName's own
    // size/position and StoryEpisodeProgress are never touched.
    void FitStoryChapterRow(void* textComponent, const std::string& text) {
        if (storyChapterMeasuring) return;
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a stale
        // pointer may belong to a different screen now (same rule as the other fits).
        const std::string path = GetUnityComponentPath(textComponent);
        const bool isNumber = path.find("ChapterListCell(Clone)/StoryChapter/Block/StoryChapterNumber") != std::string::npos;
        const bool isName = path.find("ChapterListCell(Clone)/StoryChapter/Block/StoryChapterName") != std::string::npos;
        if (!isNumber && !isName) return;

        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);
        ScopedThreadFlag measureGuard(storyChapterMeasuring);

        static auto scr_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto scr_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto scr_get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto scr_GetChild = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto scr_get_gameObject = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto scr_get_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name");
        static auto scr_get_tmpTextClass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll", "TMPro", "TMP_Text");
        static auto scr_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto scr_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto scr_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto scr_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        static auto scr_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto scr_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (!scr_get_transform || !scr_get_parent || !scr_get_childCount || !scr_GetChild ||
            !scr_get_gameObject || !scr_get_name || !scr_get_tmpTextClass ||
            !scr_get_fontSize || !scr_set_fontSize || !scr_get_text ||
            !scr_getPreferredValues) return;

        void* tr = scr_get_transform->Invoke<void*>(textComponent);
        if (!tr || !IsNativeObjectAlive(tr)) return;
        void* blockTr = scr_get_parent->Invoke<void*>(tr);
        if (!blockTr || !IsNativeObjectAlive(blockTr)) return;
        if (GetUnityObjectName(blockTr) != "Block") return;

        // Find the sibling number and name labels under the same Block by name.
        void* numberComp = nullptr;
        void* nameComp = nullptr;
        const int childCount = scr_get_childCount->Invoke<int>(blockTr);
        for (int i = 0; i < childCount && i < 32; ++i) {
            void* childTr = scr_GetChild->Invoke<void*>(blockTr, i);
            if (!childTr || !IsNativeObjectAlive(childTr)) continue;
            void* go = scr_get_gameObject->Invoke<void*>(childTr);
            if (!go || !IsNativeObjectAlive(go)) continue;
            const std::string goName = GetUnityObjectName(go);
            if (goName != "StoryChapterNumber" && goName != "StoryChapterName") continue;
            static auto scr_getComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "GetComponent", {"System.Type"});
            if (!scr_getComponent) continue;
            void* comp = scr_getComponent->Invoke<void*>(go, scr_get_tmpTextClass->GetType());
            if (!comp || !IsNativeObjectAlive(comp)) continue;
            if (goName == "StoryChapterNumber") numberComp = comp;
            else nameComp = comp;
        }
        // The label being set is always one of the two, by the path check above.
        if (isNumber) numberComp = textComponent;
        else nameComp = textComponent;
        if (!numberComp || !nameComp) return;

        // Texts: the incoming text for whichever label is being set. The number's
        // current text is NEVER read via get_text (the game sets it through a path
        // that doesn't update m_text, so get_text returns a stale string); the name
        // is a normal set_text label, so its current text may be read.
        Il2cppString* numberStr = nullptr;
        Il2cppString* nameStr = nullptr;
        std::string numberText;
        std::string nameText;
        if (isNumber) {
            numberStr = Il2cppString::New(text);
            numberText = text;
            nameStr = scr_get_text->Invoke<Il2cppString*>(nameComp);
            nameText = nameStr ? nameStr->ToString() : std::string();
        } else {
            nameStr = Il2cppString::New(text);
            nameText = text;
        }

        // Design font size of the number. Cache both the design size and the last
        // applied size so we can tell whether the game reset or reused this label.
        struct ChapterNumberInfo { bool seen = false; float designSize = 0.0f; float appliedSize = 0.0f; float cachedPrefWidth = 0.0f; };
        static std::unordered_map<void*, ChapterNumberInfo> scr_info{};
        auto& info = scr_info[numberComp];
        const float current = scr_get_fontSize->Invoke<float>(numberComp);
        if (current <= 0.0f) return;
        if (!info.seen || std::fabs(current - info.appliedSize) > 0.01f) {
            // Fresh, or the game reset/reused the label: current font size IS the design size.
            info.seen = true;
            info.designSize = current;
        }
        if (info.designSize <= 0.0f) return;

        // While the NAME is being set, never touch the number's text buffer: use the
        // cached preferred width measured at the last number set.
        if (!isNumber) {
            if (nameText.empty()) {
                if (std::fabs(current - info.designSize) > 0.01f) {
                    scr_set_fontSize->Invoke<void>(numberComp, info.designSize);
                    info.appliedSize = info.designSize;
                }
                return;
            }
            if (info.cachedPrefWidth <= 0.0f) return;

            // anchoredPosition.x of number and name: the plain RectTransform getters
            // are unavailable in this build, so read through the *_Injected pointers.
            ImageDebugVector2 numberAp{}, nameAp{};
            if (!ReadRectTransformVec2(numberComp, false, &numberAp)) return;
            if (!ReadRectTransformVec2(nameComp, false, &nameAp)) return;
            const float avail = nameAp.x - numberAp.x - 12.0f;
            if (avail <= 0.0f) return;

            const float scale = std::min(1.0f, avail / info.cachedPrefWidth);
            const float applied = info.designSize * scale;
            scr_set_fontSize->Invoke<void>(numberComp, applied);
            info.appliedSize = applied;

            static int storyChapterFitLogCount = 0;
            if (storyChapterFitLogCount < 40 && std::fabs(scale - 1.0f) > 0.01f) {
                Log::InfoFmt("[StoryChapterFit] num=%.60s name=%.60s design=%.1f pref=%.1f avail=%.1f scale=%.3f",
                             numberText.c_str(), nameText.c_str(), info.designSize, info.cachedPrefWidth, avail, scale);
                ++storyChapterFitLogCount;
            }
            return;
        }

        // While the NUMBER is being set: measure the incoming text (the original
        // setter runs afterwards and refills the buffer with that same text).
        if (numberText.empty()) {
            info.cachedPrefWidth = 0.0f;
            return;
        }

        // Preferred width of the number's incoming text at the design size.
        // Auto-sizing and word wrapping are off while measuring so
        // GetPreferredValues reports the raw single-line width.
        if (scr_set_enableAutoSizing) scr_set_enableAutoSizing->Invoke<void>(numberComp, false);
        if (scr_set_enableWordWrapping) scr_set_enableWordWrapping->Invoke<void>(numberComp, false);
        scr_set_fontSize->Invoke<void>(numberComp, info.designSize);
        const auto pref = scr_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(numberComp, numberStr);
        if (pref.x <= 0.0f) return;
        info.cachedPrefWidth = pref.x;

        if (nameText.empty()) {
            if (std::fabs(current - info.designSize) > 0.01f) {
                scr_set_fontSize->Invoke<void>(numberComp, info.designSize);
                info.appliedSize = info.designSize;
            }
            return;
        }

        // anchoredPosition.x of number and name: the plain RectTransform getters
        // are unavailable in this build, so read through the *_Injected pointers.
        ImageDebugVector2 numberAp{}, nameAp{};
        if (!ReadRectTransformVec2(numberComp, false, &numberAp)) return;
        if (!ReadRectTransformVec2(nameComp, false, &nameAp)) return;
        const float avail = nameAp.x - numberAp.x - 12.0f;
        if (avail <= 0.0f) return;

        float scale = std::min(1.0f, avail / pref.x);
        const float applied = info.designSize * scale;
        scr_set_fontSize->Invoke<void>(numberComp, applied);
        info.appliedSize = applied;

        static int storyChapterFitLogCount = 0;
        if (storyChapterFitLogCount < 40 && std::fabs(scale - 1.0f) > 0.01f) {
            Log::InfoFmt("[StoryChapterFit] num=%.60s name=%.60s design=%.1f pref=%.1f avail=%.1f scale=%.3f",
                         numberText.c_str(), nameText.c_str(), info.designSize, pref.x, avail, scale);
            ++storyChapterFitLogCount;
        }
    }

    // True when the component's path (without the " [component=...]" suffix
    // GetUnityComponentPath appends) ends with the StoryEpisodeTitle suffix.
    // Shared gate for FitStoryEpisodeTitle and GetStoryEpisodeTitleNewlineFix.
    bool IsStoryEpisodeTitleComponent(void* component) {
        constexpr const char* kEpisodeTitleSuffix = "HeaderImageContainer/StoryInfo/Layout/EpisodeInfo/StoryEpisodeTitle";
        std::string path = GetUnityComponentPath(component);
        // Drop the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        if (componentSuffix != std::string::npos) path.erase(componentSuffix);
        return path.size() >= strlen(kEpisodeTitleSuffix) &&
               path.compare(path.size() - strlen(kEpisodeTitleSuffix), strlen(kEpisodeTitleSuffix), kEpisodeTitleSuffix) == 0;
    }

    // Set while FitStoryEpisodeTitle measures/restores the episode-title font size;
    // GetPreferredValues re-enters the TMP text hooks, which must pass straight
    // through to the originals while it is set (same rule as storyChapterMeasuring).
    static thread_local bool storyEpisodeMeasuring = false;

    // Story episode list titles (#46), path "HeaderImageContainer/StoryInfo/
    // Layout/EpisodeInfo/StoryEpisodeTitle": long EN titles run off the right edge
    // (rect 850 wide; a 57-char title prefers ~1201 at the design size 48). The
    // newline helper collapses any "\n"/"\r\n" into a single space, then the title
    // is shrunk to design x min(1, rectWidth / preferredWidth) with a floor of 32;
    // if even size 32 would overflow the rect, word wrapping is turned on so the
    // title takes two lines. Short titles get the design size back with wrapping
    // off. The fit is invoked right after the newline helper at the TMP setter
    // sites (not from ProbeTextComponent) so it always measures the exact final
    // string the setter will display.
    void FitStoryEpisodeTitle(void* textComponent, const std::string& finalStr) {
        // Skip while any measuring flag is set: GetPreferredValues re-enters the
        // TMP text hooks, and a nested fit here would re-enter measurement.
        if (storyHashtagMeasuring || storyEpisodeMeasuring || storyChapterMeasuring) return;
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return;

        // Cheap component-name gate first: skip the full path walk for other labels.
        // The component name is always "StoryEpisodeTitle" for this screen.
        if (GetUnityObjectName(textComponent) != "StoryEpisodeTitle") return;

        // Shared gate (same rule as GetStoryEpisodeTitleNewlineFix): the path part
        // before the " [component=...]" suffix must END with the exact episode-title
        // suffix, classified on every call because the label is reused.
        if (!IsStoryEpisodeTitleComponent(textComponent)) return;

        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto scr_get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto scr_set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto scr_getPreferredValues = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues", {"System.String"});
        static auto scr_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (!scr_get_fontSize || !scr_set_fontSize || !scr_getPreferredValues || !scr_set_enableWordWrapping) return;

        const float rectWidth = GetTextRectWidth(textComponent);
        if (rectWidth <= 0.0f) return;

        static std::unordered_map<void*, float> designSizes{};
        auto it = designSizes.find(textComponent);
        float designSize;
        if (it != designSizes.end()) {
            designSize = it->second;
        } else {
            // First time this component is seen: the current font size IS the design
            // size (recorded once, never updated afterwards, same as the other fits).
            designSize = scr_get_fontSize->Invoke<float>(textComponent);
            if (designSize <= 0.0f) return;
            designSizes[textComponent] = designSize;
        }
        if (designSize <= 0.0f) return;

        // Empty title (label reuse/clear): restore the design size, wrapping off.
        if (finalStr.empty()) {
            ScopedThreadFlag measureGuard(storyEpisodeMeasuring);
            scr_set_fontSize->Invoke<void>(textComponent, designSize);
            scr_set_enableWordWrapping->Invoke<void>(textComponent, false);
            return;
        }

        // Measure the exact string that will be displayed (the newline-collapsed
        // final string), never text read back via get_text. GetPreferredValues
        // overwrites the displayed text buffer, so the measuring flag keeps the TMP
        // text hooks passing straight through while it runs.
        // Put the component into its measuring state first (same as FitStoryChapterRow):
        // word wrap off, auto-sizing off, font size = the recorded design size.
        Il2cppString* measureStr = Il2cppString::New(finalStr);
        if (!measureStr) return;
        float prefWidth = 0.0f;
        {
            ScopedThreadFlag measureGuard(storyEpisodeMeasuring);
            // Turn off auto-sizing and word wrapping before measuring
            static auto scr_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
            static auto scr_set_enableWordWrapping_forMeasure = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
            if (scr_set_enableAutoSizing) scr_set_enableAutoSizing->Invoke<void>(textComponent, false);
            if (scr_set_enableWordWrapping_forMeasure) scr_set_enableWordWrapping_forMeasure->Invoke<void>(textComponent, false);
            // Set font size to design size before measuring
            scr_set_fontSize->Invoke<void>(textComponent, designSize);

            const auto pref = scr_getPreferredValues->Invoke<UnityResolve::UnityType::Vector2>(textComponent, measureStr);
            prefWidth = pref.x;
        }
        if (prefWidth <= 0.0f) return;

        constexpr float kMinSize = 32.0f;
        const float floorSize = std::min(designSize, kMinSize);
        const float sizeToFit = std::max(floorSize, designSize * std::min(1.0f, rectWidth / prefWidth));
        // If even the floor size would still overflow the rect, wrap to two lines.
        const bool wrap = (designSize * rectWidth / prefWidth) < floorSize;

        scr_set_fontSize->Invoke<void>(textComponent, sizeToFit);
        scr_set_enableWordWrapping->Invoke<void>(textComponent, wrap);

        static int storyEpisodeFitLogCount = 0;
        if (storyEpisodeFitLogCount < 40) {
            Log::InfoFmt("[StoryEpisodeTitleFit] text=%.60s design=%.1f pref=%.1f applied=%.1f wrap=%d",
                         finalStr.c_str(), designSize, prefWidth, sizeToFit, wrap ? 1 : 0);
            ++storyEpisodeFitLogCount;
        }
    }

    // Story episode list titles (#46): any "\n"/"\r\n" in the title becomes a single
    // space and duplicate spaces collapse, so the title never breaks a line itself.
    // Gated by the StoryEpisodeTitle component path, same shape as
    // GetStoryTitleChapterSpacingFix. Returns the adjusted string, or the input
    // unchanged when no adjustment applies.
    std::string GetStoryEpisodeTitleNewlineFix(void* self, const std::string& finalStr) {
        if (!self || !IsNativeObjectAlive(self) || finalStr.empty()) return finalStr;
        if (finalStr.find('\n') == std::string::npos && finalStr.find('\r') == std::string::npos) return finalStr;

        // Check class first (same as FitStoryEpisodeTitle)
        auto klass = Il2cppUtils::get_class_from_instance(self);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return finalStr;

        // Cheap component-name gate first (same as FitStoryEpisodeTitle)
        if (GetUnityObjectName(self) != "StoryEpisodeTitle") return finalStr;

        // Shared gate (same rule as FitStoryEpisodeTitle): path part before the
        // " [component=...]" suffix must end with the exact episode-title suffix.
        if (!IsStoryEpisodeTitleComponent(self)) return finalStr;

        std::string out;
        out.reserve(finalStr.size());
        for (size_t i = 0; i < finalStr.size(); ++i) {
            char c = finalStr[i];
            if (c == '\r' && i + 1 < finalStr.size() && finalStr[i + 1] == '\n') { ++i; c = ' '; }
            if (c == '\n' || c == '\r') c = ' ';
            if (c == ' ' && !out.empty() && out.back() == ' ') continue;
            out.push_back(c);
        }
        if (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }

    // Issue #37: card story grid "Locked" / "Not Owned" overlay labels. The 150x50
    // label (font size 48, no auto-sizing, no wrapping) overflows its 180x180 tile:
    // the preferred widths at 48 are 195.4 ("Locked") and 299.6 ("Not Owned"). Widen
    // the label to 170 and let TMP auto-size it between 48 and 20.
    // Hardcoded design values: once auto-sizing runs get_fontSize returns the shrunk
    // size, so the current font size is never read back.
    void FitCardStoryLockLabel(void* textComponent, const std::string& text) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a stale
        // pointer may belong to a different screen now (same rule as the other fits).
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        constexpr const char* kLockLabelSuffix = "FrontRoot/Lock/SolisText";
        if (stripped.size() < strlen(kLockLabelSuffix) ||
            stripped.compare(stripped.size() - strlen(kLockLabelSuffix), strlen(kLockLabelSuffix), kLockLabelSuffix) != 0) {
            return;
        }

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        // The card story grid root sits deeper than GetUnityComponentPath's default
        // depth, so re-walk the parents with a larger depth to see the
        // CardStoryListCellThumbnail ancestor (same pattern as the filter-sheet /
        // photo-header gates). No caching: Unity pools components.
        static auto csl_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        if (!csl_get_transform) return;
        void* tr = csl_get_transform->Invoke<void*>(textComponent);
        if (!tr || !IsNativeObjectAlive(tr)) return;
        const std::string deepPath = GetUnityTransformPath(tr, 30);
        if (deepPath.find("CardStoryListCellThumbnail") == std::string::npos) return;

        static auto csl_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto csl_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto csl_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto csl_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto csl_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        if (!csl_set_enableAutoSizing || !csl_set_fontSizeMax || !csl_set_fontSizeMin ||
            !csl_set_enableWordWrapping || !csl_set_sizeDelta) return;

        // Hardcoded design values, applied every call so repeated calls on the same
        // (pooled) label are idempotent. Keep the current height.
        constexpr float kLockLabelWidth = 170.0f;
        ImageDebugVector2 sz{};
        if (!ReadRectTransformVec2(textComponent, true, &sz)) return;
        csl_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(kLockLabelWidth, sz.y));

        csl_set_enableWordWrapping->Invoke<void>(textComponent, false);
        csl_set_fontSizeMax->Invoke<void>(textComponent, 48.0f);
        csl_set_fontSizeMin->Invoke<void>(textComponent, 20.0f);
        csl_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            Log::InfoFmt("[CardStoryLockFit] path=%s text=%.40s w=%.1f->%.1f",
                         path.c_str(), text.c_str(), sz.x, kLockLabelWidth);
        }
    }

    // Issue #36: Work "Promotion" screen idol name labels. The TMP label
    // (ActGameCharacterButton/NameGroup/Name) is 160x40 (font size 40, auto-size
    // off, wrap off) and overflows its NameBackground pill: NameGroup is 256x56
    // and long names need up to ~380 px at font 40. Widen the label to the parent
    // width minus 32 (224 for the 256-wide pill) and let TMP auto-size it between
    // 40 and 18. Alignment stays MidlineCenter (4098), word wrap off. Not gated
    // on PromotionScreen: other screens may reuse the prefab.
    void FitPromotionCharacterName(void* textComponent, const std::string& text) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        // Classify by the CURRENT path on every call: components are pooled, so a
        // stale pointer may belong to a different screen now (same rule as the
        // other fits). No caching by pointer.
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        constexpr const char* kPromotionNameSuffix = "/ActGameCharacterButton/NameGroup/Name";
        if (stripped.size() < strlen(kPromotionNameSuffix) ||
            stripped.compare(stripped.size() - strlen(kPromotionNameSuffix), strlen(kPromotionNameSuffix), kPromotionNameSuffix) != 0) {
            return;
        }

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto pcf_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        if (!pcf_get_enableAutoSizing) return;

        ImageDebugVector2 sz{};
        if (!ReadRectTransformVec2(textComponent, true, &sz)) return;

        // The parent NameGroup holds the pill (NameBackground) and the label; its
        // width minus kPromotionParentInset is the target. RectTransform getters only
        // exist as the *_Injected variants, so read it through ReadRectTransformVec2.
        // Verify the parent's class first: get_parent could hand back a plain
        // Transform without a RectTransform, which would read garbage via the
        // injected getter.
        constexpr float kPromotionParentInset = 32.0f;
        static auto pcf_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto pcf_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        if (!pcf_get_transform || !pcf_get_parent) return;
        void* tr = pcf_get_transform->Invoke<void*>(textComponent);
        if (!tr || !IsNativeObjectAlive(tr)) return;
        void* parentTr = pcf_get_parent->Invoke<void*>(tr);
        if (!parentTr || !IsNativeObjectAlive(parentTr)) return;
        auto parentKlass = Il2cppUtils::get_class_from_instance(parentTr);
        if (!parentKlass || !parentKlass->name || strcmp(parentKlass->name, "RectTransform") != 0) return;
        ImageDebugVector2 parentSz{};
        // ReadRectTransformVec2 calls Component.get_transform on its argument, which
        // works on a Transform too (Transform is a Component, so get_transform
        // returns itself), so it is safe for the parent transform as well.
        if (!ReadRectTransformVec2(parentTr, true, &parentSz)) return;
        const float targetWidth = parentSz.x - kPromotionParentInset;
        if (targetWidth <= 0.0f) return;

        // Already applied (width set and auto-size on) → skip until the game
        // resets one of them, then re-apply (same rule as FitWorkCardName).
        if (std::fabs(sz.x - targetWidth) < 0.5f && pcf_get_enableAutoSizing->Invoke<bool>(textComponent)) return;

        static auto pcf_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto pcf_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto pcf_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto pcf_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto pcf_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!pcf_set_sizeDelta || !pcf_set_enableWordWrapping || !pcf_set_fontSizeMax ||
            !pcf_set_fontSizeMin || !pcf_set_enableAutoSizing) return;

        // Anchored position stays unchanged: anchors and pivot are centred, so
        // widening around the pivot keeps the label centred in the pill.
        pcf_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sz.y));

        pcf_set_enableWordWrapping->Invoke<void>(textComponent, false);
        // fontSizeMax is hardcoded because with auto-size on, TMP's font-size
        // getter returns the shrunk size, not the configured maximum.
        constexpr float kPromotionFontSizeMax = 40.0f;
        constexpr float kPromotionFontSizeMin = 18.0f;
        pcf_set_fontSizeMax->Invoke<void>(textComponent, kPromotionFontSizeMax);
        pcf_set_fontSizeMin->Invoke<void>(textComponent, kPromotionFontSizeMin);
        pcf_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            Log::InfoFmt("[PromotionNameFit] path=%s text=%.40s w=%.1f->%.1f",
                         path.c_str(), text.c_str(), sz.x, targetWidth);
        }
    }

    // Issue #50: Fan Event activity list card title labels. Each title
    // (StaminaActivityListCell(Clone)/Button/Name) is 180x60 (font size 60,
    // auto-size off, word wrap off) and overflows into the level label to its
    // right, which starts ~337 units from the title's left edge. Set the rect
    // to 315x100 and let TMP auto-size between 36 and 60 with word wrap on, so
    // long titles wrap onto two lines at a larger size instead of shrinking to
    // one small line. No GetPreferredValues (corrupts the text buffer in this game).
    void FitActivityListCellName(void* textComponent, const std::string& text) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a
        // stale pointer may belong to a different screen now (same rule as the
        // other fits). No caching by pointer.
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        constexpr const char* kActivityNameSuffix = "/StaminaActivityListCell(Clone)/Button/Name";
        if (stripped.size() < strlen(kActivityNameSuffix) ||
            stripped.compare(stripped.size() - strlen(kActivityNameSuffix), strlen(kActivityNameSuffix), kActivityNameSuffix) != 0) {
            return;
        }

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto acn_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto acn_get_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableWordWrapping");
        static auto acn_get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        if (!acn_get_enableAutoSizing || !acn_get_enableWordWrapping || !acn_get_fontSizeMax) return;

        ImageDebugVector2 sz{};
        if (!ReadRectTransformVec2(textComponent, true, &sz)) return;

        constexpr float kActivityNameWidth = 315.0f;
        constexpr float kActivityNameHeight = 100.0f;

        // Already applied (rect set, auto-size on, word wrap on and the capped
        // font size max) → skip until the game resets one of them, then
        // re-apply (same rule as FitPromotionCharacterName). Requiring height
        // 100 and word wrap on also re-fits builds that applied the earlier
        // 315x60 single-line settings. Requiring the font-size max re-fits
        // labels left at the earlier max of 60.
        if (std::fabs(sz.x - kActivityNameWidth) < 0.5f && std::fabs(sz.y - kActivityNameHeight) < 0.5f &&
            acn_get_enableAutoSizing->Invoke<bool>(textComponent) &&
            acn_get_enableWordWrapping->Invoke<bool>(textComponent) &&
            std::fabs(acn_get_fontSizeMax->Invoke<float>(textComponent) - 44.0f) < 0.5f) return;

        static auto acn_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto acn_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto acn_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto acn_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto acn_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto acn_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!acn_get_transform || !acn_set_sizeDelta || !acn_set_enableWordWrapping ||
            !acn_set_fontSizeMax || !acn_set_fontSizeMin || !acn_set_enableAutoSizing) return;

        void* tr = acn_get_transform->Invoke<void*>(textComponent);
        if (!tr || !IsNativeObjectAlive(tr)) return;

        // Pivot y=0.5, so the taller rect grows equally up and down, which the
        // card has room for.
        acn_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(kActivityNameWidth, kActivityNameHeight));

        // Word wrap on so long titles wrap onto two lines instead of shrinking.
        acn_set_enableWordWrapping->Invoke<void>(textComponent, true);
        // Hardcoded: with auto-size on the font-size getter returns the shrunk
        // size. Capped so short single-line titles (e.g. "Greeting") render
        // closer in size to wrapped two-line titles (~42–44).
        constexpr float kActivityNameFontSizeMax = 44.0f;
        constexpr float kActivityNameFontSizeMin = 36.0f;
        acn_set_fontSizeMax->Invoke<void>(textComponent, kActivityNameFontSizeMax);
        acn_set_fontSizeMin->Invoke<void>(textComponent, kActivityNameFontSizeMin);
        acn_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            Log::InfoFmt("[ActivityCellNameFit] path=%s text=%.40s w=%.1f->%.1f h=%.1f->%.1f",
                         path.c_str(), text.c_str(), sz.x, kActivityNameWidth, sz.y, kActivityNameHeight);
        }
    }

    // Issue #50: Fan Event activity list card level-cap label ("Max"). The
    // label (StaminaActivityListCell(Clone)/Button/LevelRoot/Limit) is a 60x30
    // box whose text is ~73 wide at font 32, so it overflows left into the
    // level text ("Lv40") beside it. Right-align the label to the right edge of
    // LevelRoot (x = +95 in the parent): set the pivot x to 1, move the box so
    // its right edge sits at +95, widen it to 70 and right-align the text.
    // No GetPreferredValues (corrupts the text buffer in this game).
    void FitActivityListCellLevelLimit(void* textComponent, const std::string& text) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a
        // stale pointer may belong to a different screen now (same rule as the
        // other fits). No caching by pointer.
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        constexpr const char* kActivityLimitSuffix = "/StaminaActivityListCell(Clone)/Button/LevelRoot/Limit";
        if (stripped.size() < strlen(kActivityLimitSuffix) ||
            stripped.compare(stripped.size() - strlen(kActivityLimitSuffix), strlen(kActivityLimitSuffix), kActivityLimitSuffix) != 0) {
            return;
        }

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto acl_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto acl_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        if (!acl_get_transform || !acl_get_enableAutoSizing) return;

        void* tr = acl_get_transform->Invoke<void*>(textComponent);
        if (!tr) return;

        // Read the current pivot, anchors and rect. The plain RectTransform
        // vector getters are unavailable in this build, so read anchoredPosition
        // and sizeDelta through the *_Injected pointers (ReadRectTransformVec2).
        // get_pivot is fine as a plain getter (NarrowCoreFanRateLabel uses it).
        // anchorMin/anchorMax have no *_Injected variant; the StoryLayoutProbe
        // diagnostic (commit 50447af) read them as plain Vector2 returns via
        // Invoke<Vector2>, which the Method::Invoke wrapper (a direct call
        // through the method function pointer) supports for struct returns.
        static auto acl_get_anchorMin = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchorMin");
        static auto acl_get_anchorMax = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchorMax");
        static auto acl_get_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        if (!acl_get_anchorMin || !acl_get_anchorMax || !acl_get_pivot) return;

        const auto pivot = acl_get_pivot->Invoke<UnityResolve::UnityType::Vector2>(tr);
        const auto anchorMin = acl_get_anchorMin->Invoke<UnityResolve::UnityType::Vector2>(tr);
        const auto anchorMax = acl_get_anchorMax->Invoke<UnityResolve::UnityType::Vector2>(tr);
        // Right-aligning to a fixed x only makes sense for centre-x anchors;
        // anything else leaves the layout uninterpretable.
        if (std::fabs(anchorMin.x - 0.5f) > 0.001f || std::fabs(anchorMax.x - 0.5f) > 0.001f) {
            if (Config::debugMasterDbLog) {
                Log::InfoFmt("[ActivityCellLimitFit] SKIP anchors x=(%.3f,%.3f) path=%s",
                             anchorMin.x, anchorMax.x, path.c_str());
            }
            return;
        }

        ImageDebugVector2 ap{};
        ImageDebugVector2 sz{};
        if (!ReadRectTransformVec2(textComponent, false, &ap)) return;
        if (!ReadRectTransformVec2(textComponent, true, &sz)) return;

        constexpr float kActivityLimitWidth = 70.0f;
        // LevelRoot right edge in parent coordinates (LevelRoot is 190 wide,
        // centred, so +95).
        constexpr float kActivityLimitRightX = 95.0f;

        // Already applied (width 70, pivot x 1, auto-size on) → skip until the
        // game resets one of them, then re-apply (same rule as the other fits).
        if (std::fabs(sz.x - kActivityLimitWidth) < 0.5f && std::fabs(pivot.x - 1.0f) < 0.01f &&
            acl_get_enableAutoSizing->Invoke<bool>(textComponent)) return;

        static auto acl_set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto acl_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        if (!acl_set_anchoredPosition || !acl_set_sizeDelta) return;

        // Resolve every setter before writing anything so a missing method
        // leaves the component untouched (no partial application).
        static auto acl_get_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_alignment");
        static auto acl_set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto acl_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto acl_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto acl_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto acl_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!acl_set_enableWordWrapping || !acl_set_fontSizeMax || !acl_set_fontSizeMin || !acl_set_enableAutoSizing) return;

        // Pivot setter: the plain set_pivot is usually missing from the stripped
        // build; fall back to the set_pivot_Injected pointer (same Vector2&
        // signature as the *_Injected getters) the way the existing code
        // resolves Injected methods. Resolved once (static) so the plain
        // lookup does not run GetMethod on every application.
        using SetPivotInjectedFn = void (*)(void*, UnityResolve::UnityType::Vector2*, void*);
        static auto acl_set_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_pivot", {"UnityEngine.Vector2"});
        static SetPivotInjectedFn acl_set_pivot_injected = []() -> SetPivotInjectedFn {
            if (acl_set_pivot) return nullptr;
            return reinterpret_cast<SetPivotInjectedFn>(
                Il2cppUtils::GetMethodPointer(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_pivot_Injected", {"UnityEngine.Vector2&"}));
        }();
        if (!acl_set_pivot && !acl_set_pivot_injected) {
            if (Config::debugMasterDbLog) {
                Log::InfoFmt("[ActivityCellLimitFit] SKIP no pivot setter path=%s", path.c_str());
            }
            return;
        }

        // Pivot x becomes 1 (the label's right edge): put that edge at +95 and
        // widen the box to 70 around the right edge, keeping the vertical
        // position and height.
        if (acl_set_pivot) {
            acl_set_pivot->Invoke<void>(tr, UnityResolve::UnityType::Vector2(1.0f, pivot.y));
        } else {
            UnityResolve::UnityType::Vector2 newPivot(1.0f, pivot.y);
            acl_set_pivot_injected(tr, &newPivot, nullptr);
        }
        acl_set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(kActivityLimitRightX, ap.y));
        acl_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(kActivityLimitWidth, sz.y));

        // Horizontally right-align the text, keeping the vertical bits. TMP
        // TextAlignmentOptions: the low byte holds the horizontal flags
        // (Left=1, Center=2, Right=4); the vertical flags start at 0x100.
        // Optional: skipped silently when the alignment methods are missing.
        if (acl_get_alignment && acl_set_alignment) {
            const int current = acl_get_alignment->Invoke<int>(textComponent);
            acl_set_alignment->Invoke<void>(textComponent, (current & 0xFF00) | 4);
        }

        // Auto-size between 20 and 32, word wrap off (single line).
        acl_set_enableWordWrapping->Invoke<void>(textComponent, false);
        acl_set_fontSizeMax->Invoke<void>(textComponent, 32.0f);
        acl_set_fontSizeMin->Invoke<void>(textComponent, 20.0f);
        acl_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            Log::InfoFmt("[ActivityCellLimitFit] path=%s text=%.40s w=%.1f->%.1f x=%.1f->%.1f pivotX=%.2f->1.00",
                         path.c_str(), text.c_str(), sz.x, kActivityLimitWidth, ap.x, kActivityLimitRightX, pivot.x);
        }
    }

    // Issue #52: Promotion detail screen "Return to schedule" button label. The
    // label (/ScreenRoot/Detail/CloseButton/Text, SolisText, 288x48, font 48,
    // auto-size off, wrap off, align 4098) needs ~504 units for its text but the
    // visible CloseButton frame is only 384 wide, so the label overflows. Set the
    // rect to (parent width - 48) keeping height 48 and let TMP auto-size between
    // 24 and 48 with word wrap off. No GetPreferredValues (corrupts the text
    // buffer in this game).
    void FitActivityDetailCloseButtonText(void* textComponent, const std::string& text) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        // Classify by the CURRENT path on every call: components are pooled, so a
        // stale pointer may belong to a different screen now (same rule as the
        // other fits). No caching by pointer.
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        constexpr const char* kDetailCloseTextSuffix = "/ScreenRoot/Detail/CloseButton/Text";
        if (stripped.size() < strlen(kDetailCloseTextSuffix) ||
            stripped.compare(stripped.size() - strlen(kDetailCloseTextSuffix), strlen(kDetailCloseTextSuffix), kDetailCloseTextSuffix) != 0) {
            return;
        }

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto dcf_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        if (!dcf_get_enableAutoSizing) return;

        ImageDebugVector2 sz{};
        if (!ReadRectTransformVec2(textComponent, true, &sz)) return;

        // The parent CloseButton holds the visible frame; its width minus
        // kDetailCloseParentInset is the target. RectTransform getters only
        // exist as the *_Injected variants, so read it through ReadRectTransformVec2.
        // Verify the parent's class first: get_parent could hand back a plain
        // Transform without a RectTransform, which would read garbage via the
        // injected getter.
        constexpr float kDetailCloseParentInset = 48.0f;
        static auto dcf_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto dcf_get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        if (!dcf_get_transform || !dcf_get_parent) return;
        void* tr = dcf_get_transform->Invoke<void*>(textComponent);
        if (!tr || !IsNativeObjectAlive(tr)) return;
        void* parentTr = dcf_get_parent->Invoke<void*>(tr);
        if (!parentTr || !IsNativeObjectAlive(parentTr)) return;
        auto parentKlass = Il2cppUtils::get_class_from_instance(parentTr);
        if (!parentKlass || !parentKlass->name || strcmp(parentKlass->name, "RectTransform") != 0) return;
        ImageDebugVector2 parentSz{};
        // ReadRectTransformVec2 calls Component.get_transform on its argument, which
        // works on a Transform too (Transform is a Component, so get_transform
        // returns itself), so it is safe for the parent transform as well.
        if (!ReadRectTransformVec2(parentTr, true, &parentSz)) return;
        const float targetWidth = parentSz.x - kDetailCloseParentInset;
        if (targetWidth <= 0.0f) return;

        // Already applied (width matches and auto-size on) → skip until the game
        // resets one of them, then re-apply (same rule as FitPromotionCharacterName).
        if (std::fabs(sz.x - targetWidth) < 0.5f && dcf_get_enableAutoSizing->Invoke<bool>(textComponent)) return;

        // Resolve every setter before writing anything so a missing method
        // leaves the component untouched (no partial application).
        static auto dcf_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto dcf_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto dcf_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto dcf_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto dcf_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        if (!dcf_set_sizeDelta || !dcf_set_enableWordWrapping || !dcf_set_fontSizeMax ||
            !dcf_set_fontSizeMin || !dcf_set_enableAutoSizing) return;

        // Alignment and anchored position stay unchanged: anchors and pivot are
        // centred, so resizing around the pivot keeps the label centred in the
        // button. Height stays 48.
        dcf_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetWidth, sz.y));

        dcf_set_enableWordWrapping->Invoke<void>(textComponent, false);
        // fontSizeMax is hardcoded because with auto-size on, TMP's font-size
        // getter returns the shrunk size, not the configured maximum.
        constexpr float kDetailCloseFontSizeMax = 48.0f;
        constexpr float kDetailCloseFontSizeMin = 24.0f;
        dcf_set_fontSizeMax->Invoke<void>(textComponent, kDetailCloseFontSizeMax);
        dcf_set_fontSizeMin->Invoke<void>(textComponent, kDetailCloseFontSizeMin);
        dcf_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            Log::InfoFmt("[DetailCloseButtonFit] path=%s text=%.40s w=%.1f->%.1f",
                         path.c_str(), text.c_str(), sz.x, targetWidth);
        }
    }

    // Issue #53: the Work page status labels (ActivityCells/{FanEvent,
    // Promotion,Refresh}/NotDoingRoot/Info, 200 wide) spread across the full
    // 304-wide tile. Narrow them to 240 (height stays 84), enable TMP auto-size
    // (min 20, max 30) with word wrap off so the game's explicit line breaks
    // are kept; alignment and anchors stay untouched.
    void FitWorkTileStatusInfo(void* textComponent) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return;

        // Classify by the CURRENT path on every call: cells are pooled, so a
        // stale pointer may belong to a different screen now (same rule as the
        // other fits). No caching by pointer.
        const std::string path = GetUnityComponentPath(textComponent);
        // Strip the " [component=...]" suffix GetUnityComponentPath appends.
        const auto componentSuffix = path.find(" [component=");
        std::string stripped = path;
        if (componentSuffix != std::string::npos) stripped.erase(componentSuffix);
        std::string cell;
        for (const char* name : {"FanEvent", "Promotion", "Refresh"}) {
            const std::string suffix = std::string("/ActivityCells/") + name + "/NotDoingRoot/Info";
            if (stripped.size() >= suffix.size() &&
                stripped.compare(stripped.size() - suffix.size(), suffix.size(), suffix) == 0) {
                cell = name;
                break;
            }
        }
        if (cell.empty()) return;

        static auto wti_get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto wti_get_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSizeMax");
        if (!wti_get_enableAutoSizing || !wti_get_fontSizeMax) return;

        ImageDebugVector2 sd{};
        if (!ReadRectTransformVec2(textComponent, true, &sd)) return;
        // Already applied (width narrowed, auto-size on at the max) → skip
        // until the game resets one of them, then re-apply.
        if (std::fabs(sd.x - 240.0f) < 0.5f && wti_get_enableAutoSizing->Invoke<bool>(textComponent) &&
            std::fabs(wti_get_fontSizeMax->Invoke<float>(textComponent) - 30.0f) < 0.01f) return;

        // Setting rect sizes can trigger layout / TMP dimension changes, so keep it non-reentrant.
        static thread_local bool busy = false;
        if (busy) return;
        ScopedThreadFlag busyGuard(busy);

        static auto wti_get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto wti_set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto wti_set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto wti_set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto wti_set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto wti_set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto wti_get_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        // Resolve every setter before writing anything so a missing method
        // leaves the component untouched (no partial application).
        if (!wti_get_transform || !wti_set_sizeDelta || !wti_set_enableWordWrapping ||
            !wti_set_fontSizeMax || !wti_set_fontSizeMin || !wti_set_enableAutoSizing || !wti_get_text) return;

        void* tr = wti_get_transform->Invoke<void*>(textComponent);
        if (!tr) return;

        // Width 240; height, position, pivot, anchors and alignment stay as-is.
        wti_set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(240.0f, sd.y));
        wti_set_enableWordWrapping->Invoke<void>(textComponent, false);
        wti_set_fontSizeMax->Invoke<void>(textComponent, 30.0f);
        wti_set_fontSizeMin->Invoke<void>(textComponent, 20.0f);
        wti_set_enableAutoSizing->Invoke<void>(textComponent, true);

        if (Config::debugMasterDbLog) {
            auto* infoStr = wti_get_text->Invoke<Il2cppString*>(textComponent);
            std::string rawText = infoStr ? infoStr->ToString() : std::string();
            for (char& ch : rawText) if (ch == '\n') ch = ' ';
            Log::InfoFmt("[WorkTileFit] path=%s text=%s w=%.1f->240.0",
                         stripped.c_str(), rawText.c_str(), sd.x);
        }
    }

    void ProbeTextComponent(void* textComponent, const std::string& text) {
        ProbeScreenRoot(textComponent);
        TryApplyLiveHudGeometry(textComponent, text);
        FitStoryHashtagRow(textComponent, text);
        FitCardStoryLockLabel(textComponent, text);
        FitPromotionCharacterName(textComponent, text);
        FitActivityListCellName(textComponent, text);
        FitActivityListCellLevelLimit(textComponent, text);
        FitActivityDetailCloseButtonText(textComponent, text);
        FitWorkTileStatusInfo(textComponent);
        FitStoryChapterRow(textComponent, text);
        FitOrientationSelectorLabel(textComponent, text);
        FitCallHistorySheetTitle(textComponent, text);
        FitOfficePointLabel(textComponent);
        FitSalaryActivityTitle(textComponent);
        FitCompanyEnjoyLabels(textComponent);
        FitDeckSupportPhotoAbilityName(textComponent);
        FitDeckPhotoEditAbilityName(textComponent, text);
        FitFilterSheetLabel(textComponent);
        FitWorkCardName(textComponent);
        FitWorkResultLabels(textComponent);
        FitRewardQualityLabel(textComponent, text);
        FitWorkSelectLabels(textComponent, text);
        if (!Config::debugMasterDbLog || !textComponent) return;
        static std::unordered_set<std::string> probed;
        const std::string path = GetUnityComponentPath(textComponent);
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        const std::string cls = (klass && klass->name) ? klass->name : "<unknown>";
        const std::string key = cls + "|" + path;
        if (probed.size() >= 3000 || !probed.insert(key).second) return;
        Log::InfoFmt("[TextProbe] class=%s path=%s text=%.60s", cls.c_str(), path.c_str(), text.c_str());
    }

    float GetTextRectWidth(void* textComponent);
    float EnableTextAutoFit_design(void* textComponent);

    // During a captioned call we move the portrait and the caller name up so the
    // caption has room above the call timer.
    constexpr float kPhoneCallLayoutShiftY = 220.0f;
    // Height (canvas px) between the bottom of the moved-up portrait and the top of the call timer.
    constexpr float kPhoneCaptionAreaHeight = 380.0f;
    // Caption line spacing as a multiple of the caption font size (measured on device at line-height 95%).
    constexpr float kPhoneCaptionLineSpacing = 1.24f;
    // Space kept free above and below the caption block (canvas px).
    constexpr float kPhoneCaptionPadding = 40.0f;
    // Average glyph advance as a fraction of the font size (measured on device ~0.51; slightly conservative).
    constexpr float kPhoneCaptionCharWidth = 0.52f;
    constexpr int kPhoneCaptionMaxPercent = 85;
    constexpr int kPhoneCaptionMinPercent = 40;

    struct PhoneShiftedTransform {
        void* transform;
        float x;
        float y;
    };

    std::vector<PhoneShiftedTransform> phoneShiftedTransforms{};

    void SetPhoneCallLayoutShift(void* timerComponent, bool shifted) {
        static auto set_anchoredPosition = Il2cppUtils::GetMethod(
            "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});

        if (shifted) {
            if (phoneShiftedTransforms.empty() && timerComponent && IsNativeObjectAlive(timerComponent)) {
                static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
                static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
                static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
                static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});

                void* tr = get_transform ? get_transform->Invoke<void*>(timerComponent) : nullptr;
                void* anchor = (tr && get_parent) ? get_parent->Invoke<void*>(tr) : nullptr;
                if (anchor && get_childCount && get_child) {
                    auto findChild = [&](void* parent, const char* name) -> void* {
                        const int count = get_childCount->Invoke<int>(parent);
                        for (int i = 0; i < count; ++i) {
                            void* child = get_child->Invoke<void*>(parent, i);
                            if (child && GetUnityObjectName(child) == name) return child;
                        }
                        return nullptr;
                    };
                    auto addShifted = [](void* child) {
                        if (!child) return;
                        ImageDebugVector2 cur{};
                        if (!ReadRectTransformVec2(child, false, &cur)) return;
                        phoneShiftedTransforms.push_back(PhoneShiftedTransform{child, cur.x, cur.y});
                    };

                    addShifted(findChild(anchor, "CharacterName"));
                    addShifted(findChild(anchor, "CharacterIcon"));
                    if (void* backgroundGroup = findChild(anchor, "BackGroundGroup")) {
                        addShifted(findChild(backgroundGroup, "Ripple"));
                        addShifted(findChild(backgroundGroup, "DotCircles"));
                    }
                }
            }

            if (set_anchoredPosition) {
                for (const auto& entry : phoneShiftedTransforms) {
                    if (entry.transform && IsNativeObjectAlive(entry.transform)) {
                        set_anchoredPosition->Invoke<void>(
                            entry.transform, UnityResolve::UnityType::Vector2(entry.x, entry.y + kPhoneCallLayoutShiftY));
                    }
                }
            }
        } else {
            if (set_anchoredPosition) {
                for (const auto& entry : phoneShiftedTransforms) {
                    if (entry.transform && IsNativeObjectAlive(entry.transform)) {
                        set_anchoredPosition->Invoke<void>(
                            entry.transform, UnityResolve::UnityType::Vector2(entry.x, entry.y));
                    }
                }
            }
            phoneShiftedTransforms.clear();
        }
    }

    void ApplyPhoneSubtitleTimerLayout(void* textComponent) {
        if (!textComponent || !IsNativeObjectAlive(textComponent)) return;

        // Never re-enter while invoking TMP/RectTransform setters: setting the
        // rect size can trigger further text/layout updates (see TryApplyLiveHudGeometry).
        static thread_local bool busy = false;
        if (busy) return;
        busy = true;

        static std::unordered_set<void*> styledTimers{};
        const bool firstStyle = styledTimers.insert(textComponent).second;
        if (firstStyle) {
            static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
            static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
            static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
            if (set_alignment) {
                // Bottom Center keeps the original MM:SS line pinned while subtitle lines grow upward.
                set_alignment->Invoke<void>(textComponent, 1026);
            }
            if (set_richText) set_richText->Invoke<void>(textComponent, true);
            if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, true);
        }

        // Widen the TalkTime box so captions wrap instead of running off both
        // screen edges. Re-applied on every call because the game may reset the rect.
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto rectTransform_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});

        float parentWidth = -1.0f;
        if (get_transform && get_parent && rectTransform_get_rect) {
            void* tr = get_transform->Invoke<void*>(textComponent);
            void* parentTr = tr ? get_parent->Invoke<void*>(tr) : nullptr;
            void* parentRect = parentTr ? rectTransform_get_rect->Invoke<void*>(parentTr) : nullptr;
            if (parentRect) {
                parentWidth = *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(parentRect) + 0x8);
            }
        }
        const float targetWidth = parentWidth > 0.0f ? parentWidth * 0.88f : 900.0f;

        const float curWidth = GetTextRectWidth(textComponent);
        ImageDebugVector2 sz{};
        if (curWidth > 0.0f && curWidth + 1.0f < targetWidth &&
            ReadRectTransformVec2(textComponent, true, &sz) && get_transform && set_sizeDelta) {
            void* tr = get_transform->Invoke<void*>(textComponent);
            // Adding the difference works for both centered and stretched anchors.
            if (tr) set_sizeDelta->Invoke<void>(tr, UnityResolve::UnityType::Vector2(sz.x + (targetWidth - curWidth), sz.y));
        }

        if (firstStyle) {
            Log::InfoFmt("[PhoneSubtitle] timer layout parentW=%.1f curW=%.1f targetW=%.1f",
                         parentWidth, curWidth, targetWidth);
        }

        SetPhoneCallLayoutShift(textComponent, true);

        busy = false;
    }
    bool IsPhoneCallTimerText(const std::string& text) {
        return text.length() == 5 &&
               std::isdigit(static_cast<unsigned char>(text[0])) &&
               std::isdigit(static_cast<unsigned char>(text[1])) &&
               text[2] == ':' &&
               std::isdigit(static_cast<unsigned char>(text[3])) &&
               std::isdigit(static_cast<unsigned char>(text[4]));
    }
    // Caption data contains hard "\n" breaks from the Japanese layout; flatten
    // them into single spaces so the caption wraps by width instead of growing
    // upward into the portrait above the call timer.
    std::string NormalizePhoneSubtitle(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        bool lastWasSpace = true;  // also trims leading spaces
        for (char c : text) {
            if (c == '\r') continue;
            const char ch = (c == '\n') ? ' ' : c;
            if (ch == ' ') {
                if (lastWasSpace) continue;
                lastWasSpace = true;
            } else {
                lastWasSpace = false;
            }
            out.push_back(ch);
        }
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }

    // Pick a caption size (percent of the timer font): the largest size whose
    // wrapped block still fits kPhoneCaptionAreaHeight minus padding.
    int PhoneSubtitleSizePercent(void* timerComponent, const std::string& caption, int* outLines) {
        const float width = GetTextRectWidth(timerComponent);
        const float fontSize = EnableTextAutoFit_design(timerComponent);
        if (width <= 0.0f || fontSize <= 0.0f) {
            if (outLines) *outLines = 1;
            return 75;
        }

        struct CaptionWord {
            int cps = 0;
            bool forcedBreak = false;  // a '\n' directly precedes this word
        };
        std::vector<CaptionWord> words;
        int cps = 0;
        bool pendingBreak = false;
        for (char c : caption) {
            if (c == ' ' || c == '\n') {
                if (cps > 0) {
                    words.push_back(CaptionWord{cps, pendingBreak});
                    cps = 0;
                    pendingBreak = false;
                }
                if (c == '\n') pendingBreak = true;
                continue;
            }
            if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++cps;  // UTF-8 code points
        }
        if (cps > 0) words.push_back(CaptionWord{cps, pendingBreak});
        if (words.empty()) {
            if (outLines) *outLines = 1;
            return 75;
        }

        auto linesAt = [&](int pct) {
            const float charW = fontSize * (static_cast<float>(pct) / 100.0f) * kPhoneCaptionCharWidth;
            const float wrapW = width * 0.92f;
            int lines = 1;
            float lineW = 0.0f;
            for (size_t i = 0; i < words.size(); ++i) {
                if (i > 0 && words[i].forcedBreak) {
                    ++lines;
                    lineW = 0.0f;
                }
                const float wordW = static_cast<float>(words[i].cps) * charW;
                if (lineW > 0.0f && lineW + charW + wordW > wrapW) {
                    ++lines;
                    lineW = 0.0f;
                }
                if (lineW == 0.0f && wordW > wrapW) {
                    lines += static_cast<int>(std::ceil(wordW / wrapW)) - 1;
                    lineW = std::fmod(wordW, wrapW);
                } else {
                    lineW += (lineW > 0.0f ? charW : 0.0f) + wordW;
                }
            }
            return lines;
        };

        const float maxBlock = kPhoneCaptionAreaHeight - 2.0f * kPhoneCaptionPadding;
        for (int pct = kPhoneCaptionMaxPercent; pct >= kPhoneCaptionMinPercent; pct -= 5) {
            const int lines = linesAt(pct);
            const float block = static_cast<float>(lines) * fontSize *
                                (static_cast<float>(pct) / 100.0f) * kPhoneCaptionLineSpacing;
            if (block <= maxBlock) {
                if (outLines) *outLines = lines;
                return pct;
            }
        }
        if (outLines) *outLines = linesAt(kPhoneCaptionMinPercent);
        return kPhoneCaptionMinPercent;
    }

    bool TryMakePhoneSubtitleTimerText(void* self, const std::string& origText, std::string* ret) {
        if (!Config::usePhoneSubtitles) return false;
        if (!ret || !activePhoneSubtitle.active) return false;
        if (!IsPhoneCallTimerText(origText)) return false;

        const auto componentPath = GetUnityComponentPath(self);
        const bool isPhoneTalkTime = componentPath.find("Singleton/TelephoneManager/Canvas/Anchor/TalkTime") != std::string::npos;
        if (isPhoneTalkTime) {
            phoneSubtitleTimerOwner = self;
            ApplyPhoneSubtitleTimerLayout(self);
        }
        if (Config::debugAudioLog) {
            Log::DebugFmt("ResourceDebug[PhoneSubtitle.CandidateTimerText]: object=%p path=%s text=%s subtitle=%s match=%d",
                          self,
                          componentPath.c_str(),
                          origText.c_str(),
                          currentPhoneSubtitleText.c_str(),
                          isPhoneTalkTime ? 1 : 0);
        }
        if (!isPhoneTalkTime) return false;
        if (currentPhoneSubtitleText.empty()) return false;

        const auto caption = NormalizePhoneSubtitle(FixLigature(currentPhoneSubtitleText));
        if (caption.empty()) return false;
        int lines = 1;
        const int pct = PhoneSubtitleSizePercent(self, caption, &lines);
        const float timerFontSize = EnableTextAutoFit_design(self);
        int raise = 0;
        if (timerFontSize > 0.0f) {
            const float blockHeight = static_cast<float>(lines) * timerFontSize * (static_cast<float>(pct) / 100.0f) * kPhoneCaptionLineSpacing;
            raise = static_cast<int>(std::max(0.0f, (kPhoneCaptionAreaHeight - blockHeight) * 0.5f));
        }
        *ret = "<voffset=" + std::to_string(raise) + "><size=" + std::to_string(pct) + "%><line-height=95%>" + caption +
               "</line-height></size></voffset>\n" + origText;
        return true;
    }
    std::string MakeLocalizedText(const std::string& origText, const std::string& transText, bool hasTrans) {
        auto finalStr = FixLigature(hasTrans ? transText : origText);
        Local::DumpRemainingJapaneseText(finalStr);
        return finalStr;
    }

    // StoryTitle header only (#38): insert a single space before "Ch." when the
    // game concatenated the arc name with the localized "story.chapter" string
    // ("Ch. {0}") without a separator ("Starry Sky ArcCh. 1" -> "Starry Sky Arc
    // Ch. 1"). Applies only when "Ch. " is followed by one or more ASCII digits
    // and the character before "Ch." is not already a space. Returns the
    // adjusted string, or the input unchanged when no adjustment applies. Gated by
    // the StoryTitle component path.
    std::string GetStoryTitleChapterSpacingFix(void* self, const std::string& finalStr) {
        if (!self || !IsNativeObjectAlive(self) || finalStr.empty()) return finalStr;
        const size_t chPos = finalStr.find("Ch. ");
        if (chPos == std::string::npos || chPos == 0) return finalStr;
        const char prev = finalStr[chPos - 1];
        if (prev == ' ') return finalStr;
        bool afterIsDigits = false;
        for (size_t i = chPos + 4; i < finalStr.size(); ++i) {
            const char c = finalStr[i];
            if (c >= '0' && c <= '9') afterIsDigits = true;
            else break;
        }
        if (!afterIsDigits) return finalStr;
        if (GetUnityComponentPath(self).find("HeaderImageContainer/StoryInfo/Layout/StoryTitle") == std::string::npos) return finalStr;
        return finalStr.substr(0, chPos) + " " + finalStr.substr(chPos);
    }

    bool HasTextLayoutMarker(const std::string& text) {
        return text.starts_with("[center]");
    }

    extern void* subtitleTextComponent;

    size_t Utf8CharCount(const std::string& s) {
        size_t n = 0;
        for (unsigned char c : s) {
            if ((c & 0xC0) != 0x80) ++n;
        }
        return n;
    }

    // Card detail header name ("<card title>　<idol name>"). EN titles are far
    // longer than JP and wrap to three lines, running into the "Lv N /max"
    // indicator above the name. Size this label by its visible length instead
    // of the generic JP/EN ratio so it always stays within two lines.
    bool IsCardNameLabel(void* textComponent) {
        if (!textComponent) return false;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name || strcmp(klass->name, "SolisText") != 0) return false;
        return GetUnityComponentPath(textComponent).find("CardBasicInfo/Container/Info/Layout/Name [component=Name]") != std::string::npos;
    }

    bool TryFitCardNameText(void* textComponent, const std::string& origText, std::string* transText, bool& hasTrans) {
        if (!textComponent || !transText) return false;
        const std::string base = hasTrans ? *transText : origText;
        if (base.find("<size=") != std::string::npos || base.find('\n') != std::string::npos) return false;
        std::string visible;
        bool inTag = false;
        for (char c : base) {
            if (c == '<') inTag = true;
            else if (c == '>') inTag = false;
            else if (!inTag) visible.push_back(c);
        }
        constexpr size_t kTwoLineChars = 40;
        const size_t count = Utf8CharCount(visible);
        if (count <= kTwoLineChars || !IsCardNameLabel(textComponent)) return false;
        float scale = (float)kTwoLineChars / (float)count;
        if (scale < 0.6f) scale = 0.6f;
        char buf[32];
        snprintf(buf, sizeof(buf), "<size=%d%%>", (int)(scale * 100.0f));
        *transText = std::string(buf) + base + "</size>";
        hasTrans = true;
        static std::unordered_set<std::string> logged;
        if (logged.insert(base).second) {
            Log::InfoFmt("[CardName] chars=%zu scale=%.2f text=%.80s", count, scale, base.c_str());
        }
        return true;
    }

    char PhotoDevelopingSlot(void* textComponent, const std::string& origText);

    void EnableTextAutoFit(void* textComponent, const std::string& origText, std::string& text) {
        if (!textComponent || textComponent == subtitleTextComponent) return;
        // The photo print letter slots are sized by TryMakePhotoDevelopingText.
        if (PhotoDevelopingSlot(textComponent, origText)) return;
        // Sort / Filter sheet labels are sized by FitFilterSheetLabel (#25).
        if (GetFilterSheetLabelInfo(textComponent)) return;
        // Photo Settings header titles are sized by FitPhotoHeaderTitle (#28).
        if (GetPhotoHeaderTitleInfo(textComponent)) return;
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto get_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_enableAutoSizing");
        static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
        static auto get_rectTransform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto rectTransform_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        if (!set_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax || !get_fontSize || !set_fontSize) {
            static int logged = 0;
            if (logged < 5) { Log::InfoFmt("[AutoFit] method resolve FAILED"); ++logged; }
            return;
        }
        static std::unordered_map<void*, std::string> autoFitApplied;
        auto appliedIt = autoFitApplied.find(textComponent);
        if (appliedIt != autoFitApplied.end() && appliedIt->second == text) {
            return;
        }
        float designSize = get_fontSize->Invoke<float>(textComponent);
        if (designSize <= 0.0f) return;
        bool preAuto = get_enableAutoSizing ? get_enableAutoSizing->Invoke<bool>(textComponent) : false;
        float rectW = -1.0f;
        if (get_rectTransform && rectTransform_get_rect) {
            void* tr = get_rectTransform->Invoke<void*>(textComponent);
            if (tr) {
                void* rect = rectTransform_get_rect->Invoke<void*>(tr);
                if (rect) rectW = *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(rect) + 0x8);
            }
        }
        if (rectW > 0.0f) {
            // Only constrain components the game itself auto-sizes. For fixed-size
            // labels (preAuto == false, e.g. the home footer nav) forcing auto-size
            // shrinks text the game intentionally renders at its design size (e.g.
            // "Nurture", whose JP-sized rect is narrower than the EN text).
            // Story player header title is a fixed-size single line in JP; EN
            // episode titles run off-screen, so let it shrink to fit too.
            if (!preAuto) {
                const std::string path = GetUnityComponentPath(textComponent);
                preAuto = path.find("StoryPlayerScreen(Clone)/ScreenCanvas/ScreenRoot/Header/Title [component=Title]") != std::string::npos;
            }
            if (preAuto) {
                set_fontSizeMax->Invoke<void>(textComponent, designSize);
                set_fontSizeMin->Invoke<void>(textComponent, designSize * 0.3f);
                set_enableAutoSizing->Invoke<void>(textComponent, true);
            }
        } else if (IsCardNameLabel(textComponent)) {
            // Sized by TryFitCardNameText; don't stack another <size> on it.
        } else {
            float scale = 1.0f;
            if (!origText.empty() && !text.empty()) {
                size_t jpLen = Utf8CharCount(origText);
                size_t enLen = Utf8CharCount(text);
                if (enLen > jpLen) {
                    scale = 2.6f * (float)jpLen / (float)enLen;
                    if (scale > 1.0f) scale = 1.0f;
                    if (scale < 0.55f) scale = 0.55f;
                }
            }
            if (scale < 1.0f && set_richText) {
                if (set_richText) set_richText->Invoke<void>(textComponent, true);
                char buf[64];
                snprintf(buf, sizeof(buf), "<size=%d%%>", (int)(scale * 100.0f));
                if (text == "Customize") {
                    text = "<space=60>" + std::string(buf) + text + "</size>";
                } else {
                    text = std::string(buf) + text + "</size>";
                }
            } else {
                set_enableAutoSizing->Invoke<void>(textComponent, false);
                set_fontSize->Invoke<void>(textComponent, designSize * scale);
            }
        }
        autoFitApplied[textComponent] = text;
    }

    float EnableTextAutoFit_design(void* textComponent) {
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (!get_fontSize) return -1.0f;
        return get_fontSize->Invoke<float>(textComponent);
    }

    float GetTextRectWidth(void* textComponent) {
        static auto get_rectTransform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto rectTransform_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        if (!get_rectTransform || !rectTransform_get_rect) return -1.0f;
        void* tr = get_rectTransform->Invoke<void*>(textComponent);
        if (!tr) return -1.0f;
        void* rect = rectTransform_get_rect->Invoke<void*>(tr);
        if (!rect) return -1.0f;
        return *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(rect) + 0x8);
    }

    float GetTextRectHeight(void* textComponent) {
        static auto get_rectTransform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto rectTransform_get_rect = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        if (!get_rectTransform || !rectTransform_get_rect) return -1.0f;
        void* tr = get_rectTransform->Invoke<void*>(textComponent);
        if (!tr) return -1.0f;
        void* rect = rectTransform_get_rect->Invoke<void*>(tr);
        if (!rect) return -1.0f;
        return *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(rect) + 0xC);
    }

    bool IsStoryDialogText(void* textComponent, const std::string& text) {
        if (!textComponent) return false;
        const auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name) return false;
        // NOTE: deliberately narrow. A blanket SolisText/Solis.Common match catches
        // ALL game UI (currency counters, alerts, menu labels...), force-enabling
        // word-wrap + autosize on tight boxes (counters shrink to the 30% minimum).
        // Only story components get story treatment; everything else keeps game
        // default rendering. Translated strings (hasTrans) are unaffected.
        bool isTmpLabel = strcmp(klass->name, "TextMeshProUGUI") == 0;
        bool isStoryClass = strcmp(klass->name, "MessageText") == 0 ||
            strcmp(klass->name, "SolisText") == 0;
        if (!isTmpLabel && !isStoryClass) return false;
        const std::string path = GetUnityComponentPath(textComponent);
        if (isTmpLabel && (path.find("component=Message Label]") != std::string::npos ||
                           path.find("component=Narration Label]") != std::string::npos)) {
            return true;
        }
        // Episode detail sheet (pre-story page): Title/Description come from
        // MasterLocal (already English at set-time) so they need path gating.
        if ((isTmpLabel || isStoryClass) &&
            path.find("StoryFullScreenLoading/Root/Layout/") != std::string::npos &&
            (path.find("component=Title]") != std::string::npos ||
             path.find("component=Description]") != std::string::npos)) {
            return true;
        }
        if (isStoryClass && path.find("StoryLogListCell") != std::string::npos &&
            path.find("component=Text]") != std::string::npos) {
            return true;
        }
        return false;
    }

    bool IsHomeTalkBubble(void* textComponent) {
        if (!textComponent) return false;
        const auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name) return false;
        if (strcmp(klass->name, "SolisText") != 0) return false;
        const std::string path = GetUnityComponentPath(textComponent);
        return path.find("HomeTalkScreen") != std::string::npos &&
               path.find("component=Serif]") != std::string::npos;
    }

    void FitHomeTalkBubble(void* textComponent) {
        // The talk bubble is a fixed-size 9-slice; EN strings are longer than the
        // JP originals, so let TMP autosize shrink the font to fit the box instead
        // of spilling below the bubble.
        if (!textComponent) return;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
        static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, true);
        if (!set_enableAutoSizing || !set_fontSizeMin || !set_fontSizeMax || !get_fontSize) return;
        float design = get_fontSize->Invoke<float>(textComponent);
        if (design <= 0.0f) return;
        set_fontSizeMax->Invoke<void>(textComponent, design);
        set_fontSizeMin->Invoke<void>(textComponent, design * 0.5f);
        set_enableAutoSizing->Invoke<void>(textComponent, true);
    }

    bool IsLoveMessageBubble(void* textComponent) {
        if (!textComponent) return false;
        const auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name) return false;
        if (strcmp(klass->name, "MessageText") != 0) return false;
        const std::string path = GetUnityComponentPath(textComponent);
        return path.find("LoveADVEngine") != std::string::npos &&
               path.find("Message Text") != std::string::npos;
    }

    // The VENUS Program (VenusTopScreen) bottom buttons share the generic
    // "報酬" -> "Reward" mapping, but "Reward" overflows that button. Override it
    // to "Rwd" only for this component so other Reward labels stay unchanged.
    bool TryMakeVenusRewardButtonText(void* textComponent, const std::string& origText, std::string* ret) {
        if (!ret || origText != "報酬" || !textComponent) return false;
        const std::string path = GetUnityComponentPath(textComponent);
        if (path.find("VenusTopScreen") == std::string::npos) return false;
        if (path.find("RewardButton") == std::string::npos) return false;
        *ret = "Rwd";
        return true;
    }

    // Issue #15: the photo print overlay spells 現像中 with one label per character
    // (DevelopText1..3 at x = -56, 0, +56). Returns the slot digit '1'..'3' for those
    // labels, or 0 for anything else.
    char PhotoDevelopingSlot(void* textComponent, const std::string& origText) {
        if (!textComponent) return 0;
        if (origText != "現" && origText != "像" && origText != "中") return 0;
        const std::string path = GetUnityComponentPath(textComponent);
        static const std::string kRoot = "PhotoDevelopRoot/DevelopTextRoot/DevelopText";
        const size_t at = path.find(kRoot);
        if (at == std::string::npos || at + kRoot.size() >= path.size()) return 0;
        const char slot = path[at + kRoot.size()];
        return (slot == '1' || slot == '2' || slot == '3') ? slot : 0;
    }

    // Every slot gets the whole "Developing" centred on the middle slot, and
    // <alpha=#00> hides the parts the other slots draw, so the game's per-slot bounce
    // still moves "Deve", "lop" and "ing" one after another. The outer slots get
    // a 112-unit side margin (2 x the 56-unit slot spacing) to move their centre onto
    // the middle slot. Autosize stays off so all three keep the same size.
    bool TryMakePhotoDevelopingText(void* textComponent, const std::string& origText, std::string* ret) {
        if (!ret) return false;
        const char slot = PhotoDevelopingSlot(textComponent, origText);
        if (!slot) return false;
        auto klass = Il2cppUtils::get_class_from_instance(textComponent);
        if (!klass || !klass->name ||
            (strcmp(klass->name, "SolisText") != 0 && strcmp(klass->name, "TextMeshProUGUI") != 0)) return false;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_margin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_margin", {"UnityEngine.Vector4"});
        if (!set_richText || !set_margin) return false;
        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, false);
        if (set_enableAutoSizing) set_enableAutoSizing->Invoke<void>(textComponent, false);
        set_richText->Invoke<void>(textComponent, true);
        if (set_alignment) set_alignment->Invoke<void>(textComponent, 514);  // Center
        const float left = slot == '1' ? 112.0f : 0.0f;
        const float right = slot == '3' ? 112.0f : 0.0f;
        set_margin->Invoke<void>(textComponent, UnityResolve::UnityType::Vector4(left, 0.0f, right, 0.0f));
        if (slot == '1') *ret = "Deve<alpha=#00>loping";
        else if (slot == '2') *ret = "<alpha=#00>Deve<alpha=#FF>lop<alpha=#00>ing";
        else *ret = "<alpha=#00>Develop<alpha=#FF>ing";
        return true;
    }

    // Set while FitLoveMessageBubble measures via GetPreferredValues, which
    // re-enters PopulateTextBackingArray; hooks must pass straight through.
    static thread_local bool loveMeasuring = false;


    void FitLoveMessageBubble(void* textComponent, std::string& text) {
        if (loveMeasuring) return;
        // MoshiKoi (Love) ADV message bubble. The ADV script ships hard line
        // breaks tuned for JP (3 short lines) inside a fixed-size 9-slice bubble
        // that never wraps, so EN lines run off the right edge and overflow the
        // box. Fix: drop the hard breaks, enable word-wrap, then shrink uniformly
        // with a <size> tag so the wrapped text fits the fixed box. (TMP autosize
        // renders this component blank, so we compute the scale ourselves.)
        if (!textComponent) return;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, true);
        if (set_richText) set_richText->Invoke<void>(textComponent, true);
        if (!get_fontSize) return;
        // Strip any <size=NN%>...</size> we added on a previous pass.
        if (text.rfind("<size=", 0) == 0) {
            size_t e = text.find("%>");
            if (e != std::string::npos) text.erase(0, e + 2);
            if (text.size() >= 7 && text.compare(text.size() - 7, 7, "</size>") == 0)
                text.erase(text.size() - 7);
        }
        // Drop hard line breaks so the paragraph wraps naturally.
        {
            std::string s; s.reserve(text.size() + 8);
            bool prevSpace = false;
            for (char c : text) {
                if (c == '\n' || c == '\r') { if (!prevSpace) { s += ' '; prevSpace = true; } continue; }
                if (c == ' ') { if (prevSpace) continue; prevSpace = true; }
                else prevSpace = false;
                s += c;
            }
            while (!s.empty() && s.back() == ' ') s.pop_back();
            text.swap(s);
        }
        static std::unordered_map<void*, float> loveDesign;
        float design = get_fontSize->Invoke<float>(textComponent);
        auto it = loveDesign.find(textComponent);
        if (it != loveDesign.end()) { if (it->second > design) design = it->second; }
        else loveDesign[textComponent] = design;
        if (design <= 0.0f) return;
        float rectW = GetTextRectWidth(textComponent);
        float rectH = GetTextRectHeight(textComponent);
        float scale = 1.0f;
        size_t chars = Utf8CharCount(text);
        if (rectW > 0.0f && rectH > 0.0f && chars > 0) {
            // Shrinking the font also widens each line, so the line count
            // falls with the scale; measure the wrapped height with TMP itself
            // and binary-search the largest <size> percent that fits the box.
            struct LoveVec2 { float x; float y; };
            static auto getPreferred = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues",
                                                              {"System.String", "System.Single", "System.Single"});
            const char* mode = "measure";
            float fullH = 0.0f, fitH = 0.0f;
            if (getPreferred) {
                auto measure = [&](int pct) -> float {
                    std::string probe = pct >= 100 ? text : ("<size=" + std::to_string(pct) + "%>" + text + "</size>");
                    loveMeasuring = true;
                    const float h = getPreferred->Invoke<LoveVec2>(textComponent, Il2cppString::New(probe), rectW, 100000.0f).y;
                    loveMeasuring = false;
                    return h;
                };
                fullH = measure(100);
                int best = 100;
                if (fullH > rectH) {
                    int lo = 50, hi = 99;
                    best = 50;
                    while (lo <= hi) {
                        int mid = (lo + hi) / 2;
                        float h = measure(mid);
                        if (h > 0.0f && h <= rectH) { best = mid; fitH = h; lo = mid + 1; }
                        else hi = mid - 1;
                    }
                } else {
                    fitH = fullH;
                }
                scale = best / 100.0f;
            }
            if (!getPreferred || fullH <= 0.0f) {
                // Fallback estimate: lines(s) = ceil(estLines * s), each s*lineH tall.
                mode = "estimate";
                float charsPerLine = rectW / (design * 0.55f) * 0.9f;
                if (charsPerLine < 1.0f) charsPerLine = 1.0f;
                float estLines = (float)chars / charsPerLine;
                float maxLines = rectH / (design * 1.3f);
                if (maxLines < 1.0f) maxLines = 1.0f;
                scale = 1.0f;
                while (scale > 0.5f && std::ceil(estLines * scale) * scale > maxLines) scale -= 0.01f;
            }
            if (scale > 1.0f) scale = 1.0f;
            if (scale < 0.5f) scale = 0.5f;
            Log::InfoFmt("[LoveFit] mode=%s design=%.1f rectW=%.1f rectH=%.1f chars=%zu fullH=%.1f fitH=%.1f scale=%.2f text=%.60s",
                         mode, design, rectW, rectH, chars, fullH, fitH, scale, text.c_str());
        } else {
            Log::InfoFmt("[LoveFit] skip design=%.1f rectW=%.1f rectH=%.1f chars=%zu", design, rectW, rectH, chars);
        }
        if (scale < 0.999f) {
            char buf[32];
            snprintf(buf, sizeof(buf), "<size=%d%%>", (int)(scale * 100.0f + 0.5f));
            text = std::string(buf) + text + "</size>";
        }
    }

    // Break `seg` (no '\n' inside) into `pieces` lines at the spaces closest to
    // the even split points. Stops early if a piece has no space to break at.
    static std::string SplitLineBalanced(const std::string& seg, size_t pieces) {
        if (pieces < 2) return seg;
        std::vector<size_t> starts; // byte offset of every UTF-8 char start
        for (size_t k = 0; k < seg.size(); ++k)
            if ((seg[k] & 0xC0) != 0x80) starts.push_back(k);
        const size_t n = starts.size();
        std::string out = seg;
        size_t prev = 0; // char index after the previous break
        for (size_t j = 1; j < pieces; ++j) {
            size_t ideal = n * j / pieces;
            size_t best = (size_t)-1, bestDist = (size_t)-1;
            for (size_t c = prev + 1; c + 1 < n; ++c) {
                if (seg[starts[c]] != ' ') continue;
                size_t d = c > ideal ? c - ideal : ideal - c;
                if (d < bestDist) { bestDist = d; best = c; }
            }
            if (best == (size_t)-1) break;
            out[starts[best]] = '\n';
            prev = best;
        }
        return out;
    }

    static size_t LongestLineChars(const std::string& text) {
        size_t longest = 0, cur = 0;
        for (char c : text) {
            if (c == '\n') { if (cur > longest) longest = cur; cur = 0; }
            else if ((c & 0xC0) != 0x80) ++cur;
        }
        return cur > longest ? cur : longest;
    }

    // Wide ADV caption over the video player. Font advance measured ~0.74em;
    // 0.78 leaves margin. Split a single long line into 2 balanced lines and
    // shrink the font so the longest one fits the rect width -> never more
    // than 2 rows, so the speaker label / video controls stay clear.
    static void FitStoryCaption(void* textComponent, float rectW, std::string& text) {
        static auto get_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_fontSize");
        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
        // We shrink fontSize ourselves, so remember the original (design) size.
        static std::unordered_map<void*, float> captionDesign;
        const float kAdvanceEm = 0.78f;
        const float kMinSize = 30.0f;
        float cur = get_fontSize ? get_fontSize->Invoke<float>(textComponent) : -1.0f;
        float& design = captionDesign[textComponent];
        if (cur > design) design = cur; // first sight, or pointer reused by a bigger label
        if (design <= 0.0f) return;
        const size_t perLine = (size_t)(rectW / (design * kAdvanceEm));
        // Only split text that has no breaks yet: our own 2-line output comes
        // back through set_text, and must be left byte-identical.
        if (text.find('\n') == std::string::npos && Utf8CharCount(text) > perLine)
            text = SplitLineBalanced(text, 2);
        size_t longest = LongestLineChars(text);
        float target = design;
        if (longest > 0) {
            float fit = rectW / ((float)longest * kAdvanceEm);
            if (fit < target) target = fit;
        }
        // Height cap: the caption rect is one row tall by design, so a 2nd
        // row at near-full size runs into the speaker label below. Cap
        // multi-row captions at a fixed size that clears the label.
        const float kMultiRowMax = 38.0f;
        const size_t rows = 1 + std::count(text.begin(), text.end(), '\n');
        if (rows >= 2 && target > kMultiRowMax) target = kMultiRowMax;
        if (target < kMinSize) target = kMinSize;
        if (set_enableAutoSizing) set_enableAutoSizing->Invoke<void>(textComponent, false);
        if (set_fontSize) set_fontSize->Invoke<void>(textComponent, target);
        static int capLogged = 0;
        if (capLogged < 300) {
            Log::InfoFmt("[CaptionFit] design=%.1f rectW=%.1f rows=%zu perLine=%zu longest=%zu target=%.1f text=%.70s",
                         design, rectW, rows, perLine, longest, target, text.c_str());
            ++capLogged;
        }
    }

    // Shared by the log cell text fit and the log list cell-height hook.
    static void RepairLogCellBreaks(std::string& text) {
        if (text.find(' ') == std::string::npos) return;
        // Repair engine-copied layout breaks: log cells receive the live
        // bubble's laid-out lines WITH hard breaks. The engine emits both
        // mid-word splits ("su\ndden") and spaceless word-boundary splits
        // ("to\nbe", "not\nofficial"), so spacing alone can't tell them apart.
        // Drop a '\n' only when the current line already reached layout length
        // (>=15 text chars); then join with "" only when the merged token is a
        // known story word while the two fragments aren't both known words
        // (len>1) — else join with " ". Short lines keep breaks (translator
        // intent). Latin sentences only (require an ASCII space) so JP
        // intentional breaks are never touched.
        std::string fixed;
        fixed.reserve(text.size());
        size_t lineLen = 0;
        bool inTag = false;
        auto isAsciiLetter = [](char ch) {
            return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        };
        auto lowerAscii = [](std::string s) {
            for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch += (char)('a' - 'A');
            return s;
        };
        for (size_t i = 0; i < text.size(); ++i) {
            char c = text[i];
            if (c == '<') inTag = true;
            if (c == '\n') {
                inTag = false;
                size_t j = i + 1;
                while (j < text.size() && (text[j] == ' ' || text[j] == '\r')) ++j;
                char prev = fixed.empty() ? 0 : fixed.back();
                char next = (j < text.size()) ? text[j] : 0;
                if (lineLen >= 15 && next != 0) {
                    if (prev == ' ') {
                        // space already present: add nothing (skip duplicates)
                    } else if (isAsciiLetter(prev) && isAsciiLetter(next)) {
                        size_t a = fixed.size();
                        while (a > 0 && isAsciiLetter(fixed[a - 1])) --a;
                        size_t b = j;
                        while (b < text.size() && isAsciiLetter(text[b])) ++b;
                        std::string fragA = lowerAscii(fixed.substr(a));
                        std::string fragB = lowerAscii(text.substr(j, b - j));
                        bool mergedKnown = StoryWordKnown(fragA + fragB);
                        if (!mergedKnown) fixed += ' ';
                        // else mid-word split: join with "" (add nothing).
                        // (Deliberately no both-parts-known exception: spaceless
                        // breaks are overwhelmingly engine mid-word char-splits,
                        // and short fragments like "ne"/"ed" pollute the dict —
                        // "ne|ed" was mis-spaced to "ne ed", and the layout then
                        // split at that inserted space. Genuine boundary splits
                        // keep their space via prev==' ', or stay spaceless but
                        // unmerged like "to|be" -> "to be".)
                    } else {
                        fixed += ' ';
                    }
                    // joined line continues (no lineLen reset)
                } else if (next == 0) {
                    // trailing break: drop
                } else {
                    fixed += '\n';
                    lineLen = 0;
                }
                i = j - 1;
                continue;
            }
            fixed += c;
            if (!inTag && (c & 0xC0) != 0x80) ++lineLen;
            if (c == '>') inTag = false;
        }
        text.swap(fixed);
    }

    // Story log bubble. Its rect is content-sized (0 on first bind, then varies
    // with the text), so it is NOT used: fixed char budgets measured on device
    // (~36 chars fit at full size, ~0.55em advance @ design 40).
    // The log list sizes each cell from StoryLogListItemModel.get_LineCount,
    // which only has heights for 1-3 lines, so the layout never exceeds 3
    // (an overlong text is rebalanced into 3 lines and shrunk by the fit).
    static const size_t kLogMaxLines = 3;

    // Breaks long segments of a (repaired) log text; returns the line count.
    static size_t LayoutLogCellLines(std::string& text) {
        const size_t kSplitAbove = 38; // segments longer than this get broken
        const size_t kPerLine = 34;    // target chars per line when breaking
        std::string laid;
        size_t lines = 1;
        size_t segStart = 0;
        for (size_t i = 0; i <= text.size(); ++i) {
            if (i == text.size() || text[i] == '\n') {
                std::string seg = text.substr(segStart, i - segStart);
                size_t chars = Utf8CharCount(seg);
                if (chars > kSplitAbove)
                    seg = SplitLineBalanced(seg, (chars + kPerLine - 1) / kPerLine);
                laid += seg;
                if (i < text.size()) laid += '\n';
                segStart = i + 1;
            }
        }
        lines = 1 + std::count(laid.begin(), laid.end(), '\n');
        if (lines > kLogMaxLines) {
            std::string joined;
            for (char c : laid) {
                if (c == '\n') {
                    if (!joined.empty() && joined.back() != ' ') joined += ' ';
                } else {
                    joined += c;
                }
            }
            laid = SplitLineBalanced(joined, kLogMaxLines);
            lines = 1 + std::count(laid.begin(), laid.end(), '\n');
        }
        text.swap(laid);
        return lines;
    }

    static void FitStoryLogCell(void* textComponent, bool hadTag, std::string& text) {
        const float kFullFit = 36.0f;  // longest line that fits at 100%
        if (!hadTag) LayoutLogCellLines(text);
        size_t longest = LongestLineChars(text);
        float scale = 1.0f;
        if (longest > 0) {
            scale = kFullFit / (float)longest;
            if (scale > 1.0f) scale = 1.0f;
            if (scale < 0.6f) scale = 0.6f;
        }
        static int logFitLogged = 0;
        if (logFitLogged < 60) {
            Log::InfoFmt("[LogFit] hadTag=%d longest=%zu scale=%.2f text=%.70s",
                         hadTag ? 1 : 0, longest, scale, text.c_str());
            ++logFitLogged;
        }
        if (scale < 1.0f) {
            static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
            if (set_richText) set_richText->Invoke<void>(textComponent, true);
            char buf[64];
            snprintf(buf, sizeof(buf), "<size=%d%%>", (int)(scale * 100.0f));
            text = std::string(buf) + text + "</size>";
        }
    }

    void EnableStoryDialogText(void* textComponent, const std::string& origText, std::string& text) {
        if (!textComponent) return;
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(textComponent, true);
        const std::string path = GetUnityComponentPath(textComponent);
        bool isLogCell = path.find("component=Text]") != std::string::npos &&
            path.find("StoryLogListCell") != std::string::npos;
        // Narration Label (scene/setting captions) shares the Message Label layout.
        bool isMsgLabel = path.find("component=Message Label]") != std::string::npos ||
            path.find("component=Narration Label]") != std::string::npos;
        bool isDetailSheet = path.find("StoryFullScreenLoading/Root/Layout/") != std::string::npos &&
            (path.find("component=Title]") != std::string::npos ||
             path.find("component=Description]") != std::string::npos);
        // Strip a previously applied <size=NN%>...</size> wrap (the reveal/log
        // re-sets strings, so a tagged string can come back through here).
        // hadTag means WE laid this out last pass: skip repair+re-split so our
        // own breaks are never eaten (keeps output byte-stable -> map converges).
        bool hadTag = false;
        if (text.rfind("<size=", 0) == 0) {
            size_t tagEnd = text.find("%>");
            if (tagEnd != std::string::npos) { text.erase(0, tagEnd + 2); hadTag = true; }
        }
        {
            const std::string closeTag = "</size>";
            if (text.size() >= closeTag.size() &&
                text.compare(text.size() - closeTag.size(), closeTag.size(), closeTag) == 0) {
                text.erase(text.size() - closeTag.size());
            }
        }
        if (isLogCell && !hadTag) RepairLogCellBreaks(text);
        if (isDetailSheet) {
            // Episode detail page (pre-story sheet): these boxes clip/overlap
            // instead of growing, so force TMP autosize (max=design, min=30%)
            // and let the engine shrink the font to fit. The string itself is
            // left untouched (no <size> tag, no re-layout).
            float detailDesign = EnableTextAutoFit_design(textComponent);
            if (detailDesign > 0.0f) {
                static auto set_enableAutoSizing = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableAutoSizing", {"System.Boolean"});
                static auto set_fontSizeMin = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMin", {"System.Single"});
                static auto set_fontSizeMax = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSizeMax", {"System.Single"});
                if (set_enableAutoSizing && set_fontSizeMin && set_fontSizeMax) {
                    set_fontSizeMax->Invoke<void>(textComponent, detailDesign);
                    set_fontSizeMin->Invoke<void>(textComponent, detailDesign * 0.3f);
                    set_enableAutoSizing->Invoke<void>(textComponent, true);
                }
            }
            return;
        }
        if (isLogCell || isMsgLabel) {
            if (isLogCell) { FitStoryLogCell(textComponent, hadTag, text); return; }
            {
                float captionW = GetTextRectWidth(textComponent);
                if (captionW > 1000.0f) { FitStoryCaption(textComponent, captionW, text); return; }
            }
            // Base single-line capacity at full size (char-split observed
            // ~17-19/line on the portrait dialogue boxes). Some story text
            // (e.g. the captions overlaying the landscape video player) renders
            // into a much wider box, so widen the capacity when the component's
            // rect is wider than the empirical portrait assumption -- otherwise
            // long wrapped lines get shrunk far more than needed.
            const float baseCap = isLogCell ? 18.0f : 17.0f;
            float design = EnableTextAutoFit_design(textComponent);
            float cap = baseCap;
            float rectW = GetTextRectWidth(textComponent);
            if (design > 0.0f && rectW > 0.0f) {
                float dynamicCap = rectW / design / 0.55f; // avg Latin advance ~0.55em
                if (dynamicCap > cap) cap = dynamicCap;
                if (cap > 45.0f) cap = 45.0f;
            }
            // Lay out segments longer than singleMax onto 2 lines at a word
            // boundary: the engine respects explicit breaks but char-splits
            // unbroken long lines, so we break them ourselves at spaces.
            // (Skipped when hadTag: our own layout is reused as-is.)
            const size_t singleMax = (size_t)(cap / 0.7f); // ~25/24 chars
            if (!hadTag) {
                std::string laid;
                laid.reserve(text.size() + 4);
                size_t segStart = 0;
                for (size_t i = 0; i <= text.size(); ++i) {
                    if (i == text.size() || text[i] == '\n') {
                        size_t segChars = 0;
                        for (size_t k = segStart; k < i; ++k)
                            if ((text[k] & 0xC0) != 0x80) ++segChars;
                        if (segChars > singleMax) {
                            size_t midChar = segChars / 2;
                            size_t charIdx = 0;
                            size_t bestPos = std::string::npos;
                            size_t bestDist = (size_t)-1;
                            for (size_t k = segStart; k < i; ++k) {
                                if ((text[k] & 0xC0) == 0x80) continue;
                                if (text[k] == ' ') {
                                    size_t d = charIdx > midChar ? charIdx - midChar : midChar - charIdx;
                                    if (d < bestDist) { bestDist = d; bestPos = k; }
                                }
                                ++charIdx;
                            }
                            if (bestPos == std::string::npos) {
                                bestPos = segStart + (i - segStart) / 2;
                                while (bestPos < i && (text[bestPos] & 0xC0) == 0x80) ++bestPos;
                            }
                            laid.append(text, segStart, bestPos - segStart);
                            laid += '\n';
                            size_t cont = bestPos;
                            if (cont < i && text[cont] == ' ') ++cont;
                            laid.append(text, cont, i - cont);
                        } else {
                            laid.append(text, segStart, i - segStart);
                        }
                        if (i < text.size()) laid += '\n';
                        segStart = i + 1;
                    }
                }
                text.swap(laid);
            }
            float scale = 1.0f;
            // Longest laid-out line drives the uniform shrink.
            size_t longest = 0, cur = 0;
            for (char c : text) {
                if (c == '\n') { if (cur > longest) longest = cur; cur = 0; }
                else if ((c & 0xC0) != 0x80) ++cur;
            }
            if (cur > longest) longest = cur;
            size_t enLen = Utf8CharCount(text);
            if (design > 0.0f && enLen > 10 && longest > 0) {
                scale = cap / (float)longest;
                if (scale > 1.0f) scale = 1.0f;
                if (scale < 0.55f) scale = 0.55f;
            }
            static int storyFitLogged = 0;
            if (storyFitLogged < 200) {
                Log::InfoFmt("[StoryFit] path=%s design=%.1f rectW=%.1f cap=%.1f longest=%zu scale=%.2f text=%.70s",
                             path.c_str(), design, rectW, cap, longest, scale, text.c_str());
                ++storyFitLogged;
            }
            if (scale < 1.0f) {
                static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
                if (set_richText) set_richText->Invoke<void>(textComponent, true);
                char buf[64];
                snprintf(buf, sizeof(buf), "<size=%d%%>", (int)(scale * 100.0f));
                text = std::string(buf) + text + "</size>";
            }
            return;
        }
        EnableTextAutoFit(textComponent, origText, text);
    }

    void EnableLegacyTextAutoFit(void* textComponent) {
        if (!textComponent) return;
        static auto set_resizeTextForBestFit = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Text", "set_resizeTextForBestFit", {"System.Boolean"});
        static auto set_resizeTextMaxSize = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Text", "set_resizeTextMaxSize", {"System.Int32"});
        static auto set_resizeTextMinSize = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Text", "set_resizeTextMinSize", {"System.Int32"});
        if (!set_resizeTextForBestFit || !set_resizeTextMaxSize || !set_resizeTextMinSize) {
            static int logged = 0;
            if (logged < 5) { Log::InfoFmt("[AutoFit] legacy method resolve FAILED"); ++logged; }
            return;
        }
        static std::unordered_set<void*> legacyFitApplied;
        if (legacyFitApplied.count(textComponent)) return;
        legacyFitApplied.insert(textComponent);
        set_resizeTextForBestFit->Invoke<void>(textComponent, true);
        set_resizeTextMaxSize->Invoke<void>(textComponent, 64);
        set_resizeTextMinSize->Invoke<void>(textComponent, 8);
    }

    // StoryLogListItemModel sizes each log cell from get_LineCount
    // (Text.Length/19+1), which only has heights for 2-3 lines; English text
    // would get the 1-line height while we draw up to 3 lines. Report the
    // line count we actually lay out.
    DEFINE_HOOK(int, StoryLogListItemModel_get_LineCount, (void* self, void* mtd)) {
        int orig = StoryLogListItemModel_get_LineCount_Orig(self, mtd);
        if (!self) return orig;
        auto* str = *reinterpret_cast<Il2cppString**>(reinterpret_cast<uintptr_t>(self) + 0x18);
        if (!str) return orig;
        std::string text = str->ToString();
        if (text.find(' ') == std::string::npos) return orig; // JP: keep engine count
        if (text.compare(0, 6, "<size=") == 0) {
            auto gt = text.find('>');
            if (gt != std::string::npos) text.erase(0, gt + 1);
            auto tail = text.rfind("</size>");
            if (tail != std::string::npos) text.erase(tail);
        }
        RepairLogCellBreaks(text);
        size_t lines = LayoutLogCellLines(text);
        int ours = (int)std::min(std::max<size_t>(lines, 1), kLogMaxLines);
        static int lcLogged = 0;
        if (lcLogged < 40) {
            Log::InfoFmt("[LogLineCount] orig=%d ours=%d text=%.60s", orig, ours, text.c_str());
            ++lcLogged;
        }
        return ours;
    }

    void ApplyCenterTextLayout(void* textComponent) {
        if (!textComponent) return;
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
        if (set_richText) set_richText->Invoke<void>(textComponent, true);
        if (set_alignment) set_alignment->Invoke<void>(textComponent, 514);
    }

    bool ApplyTextLayoutMarkers(void* textComponent, std::string& text) {
        if (!textComponent || !HasTextLayoutMarker(text)) return false;
        text.erase(0, 8);
        ApplyCenterTextLayout(textComponent);
        return true;
    }

    // Issue #8: the incoming-call label (TelephoneManager/.../CallingMessage/Text)
    // is a 180-wide left-aligned box sized for the JP label, and the waiting dots
    // (CallingMessage/WaitingAnimation) sit at a fixed x, so a longer translated
    // label runs under the dots. Centre "label + gap + dots" as one group inside
    // CallingMessage, sized from the full label (the game types it out one
    // character at a time, so the current text is often only a prefix).
    constexpr float kCallingDotsGap = 16.0f;
    constexpr float kCallingDotsHalfWidth = 52.5f;  // half of the 105-wide dot group (icons at x=-40..40, 25 wide)
    static void* callingMessageMeasured = nullptr;
    static float callingMessageWidth = -1.0f;
    static thread_local bool callingLayoutBusy = false;

    void FixPhoneCallingMessageLayout(void* textComponent, const std::string& currentText) {
        if (loveMeasuring || callingLayoutBusy || !textComponent || !IsNativeObjectAlive(textComponent)) return;
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto get_parent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_childCount = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_childCount");
        static auto get_child = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetChild", {"System.Int32"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        static auto getPreferred = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "GetPreferredValues",
                                                          {"System.String", "System.Single", "System.Single"});
        if (!get_transform || !get_parent || !get_childCount || !get_child || !set_anchoredPosition || !set_sizeDelta || !getPreferred) return;

        // Classify on every call (Unity reuses components): GameObject "Text"
        // whose parent is "CallingMessage" under TelephoneManager.
        void* textTr = get_transform->Invoke<void*>(textComponent);
        if (!textTr || GetUnityObjectName(textTr) != "Text") return;
        void* callingMessage = get_parent->Invoke<void*>(textTr);
        if (!callingMessage || GetUnityObjectName(callingMessage) != "CallingMessage") return;
        if (GetUnityTransformPath(callingMessage).find("TelephoneManager") == std::string::npos) return;

        void* dotsTr = nullptr;
        const int count = get_childCount->Invoke<int>(callingMessage);
        for (int i = 0; i < count; ++i) {
            void* child = get_child->Invoke<void*>(callingMessage, i);
            if (child && GetUnityObjectName(child) == "WaitingAnimation") { dotsTr = child; break; }
        }

        // Guard the whole update: the measure and the RectTransform setters below
        // may re-enter the TMP text hooks.
        callingLayoutBusy = true;
        float textW = callingMessageWidth;
        if (callingMessageMeasured != textComponent || textW <= 0.0f) {
            // Only the full translated label may be cached; without it, fall back
            // to the current (possibly partial) text and re-measure every time.
            std::string fullLabel;
            const bool haveFull = Local::GetI18n("telephone.calling", &fullLabel) && !fullLabel.empty();
            if (!haveFull) fullLabel = currentText;
            struct CallingVec2 { float x; float y; };
            textW = 0.0f;
            if (!fullLabel.empty()) {
                loveMeasuring = true;
                textW = getPreferred->Invoke<CallingVec2>(textComponent, Il2cppString::New(fullLabel), 100000.0f, 100000.0f).x;
                loveMeasuring = false;
            }
            if (textW <= 0.0f) { callingLayoutBusy = false; return; }
            if (haveFull) {
                callingMessageMeasured = textComponent;
                callingMessageWidth = textW;
            }
        }

        const float boxW = textW + 4.0f;  // slack so the label never wraps
        const float groupW = textW + (dotsTr ? kCallingDotsGap + 2.0f * kCallingDotsHalfWidth : 0.0f);
        const float left = -groupW * 0.5f;

        ImageDebugVector2 ap{}, sd{};
        if (!ReadRectTransformVec2(textComponent, false, &ap) || !ReadRectTransformVec2(textComponent, true, &sd)) {
            callingLayoutBusy = false;
            return;
        }
        set_sizeDelta->Invoke<void>(textTr, UnityResolve::UnityType::Vector2(boxW, sd.y));
        set_anchoredPosition->Invoke<void>(textTr, UnityResolve::UnityType::Vector2(left + boxW * 0.5f, ap.y));
        if (dotsTr) {
            ImageDebugVector2 dap{};
            if (ReadRectTransformVec2(dotsTr, false, &dap)) {
                set_anchoredPosition->Invoke<void>(dotsTr, UnityResolve::UnityType::Vector2(left + textW + kCallingDotsGap + kCallingDotsHalfWidth, dap.y));
            }
        }
        callingLayoutBusy = false;
    }

    DEFINE_HOOK(void, TMP_Text_PopulateTextBackingArray, (void* self, UnityResolve::UnityType::String* text, int start, int length)) {
        DeckPhotoNameWrapOnExit deckPhotoNameWrapOnExit{self};
        FilterSheetCellLabelOnExit filterSheetCellLabelOnExit{self};
        PhotoHeaderTitleOnExit photoHeaderTitleOnExit{self};
        if (!text || loveMeasuring || storyHashtagMeasuring || storyChapterMeasuring || storyEpisodeMeasuring || filterSheetMeasuringComponent == self) {
            return TMP_Text_PopulateTextBackingArray_Orig(self, text, start, length);
        }

        static auto Substring = Il2cppUtils::GetMethod("mscorlib.dll", "System", "String", "Substring",
                                                       {"System.Int32", "System.Int32"});

        const std::string origText = Substring->Invoke<Il2cppString*>(text, start, length)->ToString();
        ProbeTextComponent(self, origText);
        FixPhoneCallingMessageLayout(self, origText);
        std::string phoneSubtitleText;
        if (TryMakePhoneSubtitleTimerText(self, origText, &phoneSubtitleText)) {
            const auto newText = UnityResolve::UnityType::String::New(phoneSubtitleText);
            UpdateFont(self);
            TMP_Text_PopulateTextBackingArray_Orig(self, newText, 0, newText->length);
            UpdateFont(self);
            return;
        }
        std::string transText;
        const bool isStory = IsStoryDialogText(self, origText);
        const bool isTalkBubble = IsHomeTalkBubble(self);
        const bool isLoveBubble = IsLoveMessageBubble(self);
        bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
        if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
        if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
        TryFitCardNameText(self, origText, &transText, hasTrans);
        std::string finalStr = GetStoryEpisodeTitleNewlineFix(self, GetStoryTitleChapterSpacingFix(self, MakeLocalizedText(origText, transText, hasTrans)));

        if (hasTrans || finalStr != origText || HasTextLayoutMarker(finalStr) || isStory || isTalkBubble || isLoveBubble) {
            ApplyTextLayoutMarkers(self, finalStr);
            FitStoryEpisodeTitle(self, finalStr);
            if (isStory) {
                EnableStoryDialogText(self, origText, finalStr);
            } else if (isTalkBubble) {
                FitHomeTalkBubble(self);
            } else if (isLoveBubble) {
                FitLoveMessageBubble(self, finalStr);
            } else {
                EnableTextAutoFit(self, origText, finalStr);
            }
            const auto newText = UnityResolve::UnityType::String::New(finalStr);
            UpdateFont(self);
            TMP_Text_PopulateTextBackingArray_Orig(self, newText, 0, newText->length);
            UpdateFont(self);
            return;
        }

        if (Config::textTest) {
            TMP_Text_PopulateTextBackingArray_Orig(self, UnityResolve::UnityType::String::New("[TP]" + text->ToString()), start, length + 4);
        }
        else {
            // Passthrough set of the label: fit with the original text so a
            // reused title never keeps the previous title's shrink/wrap.
            FitStoryEpisodeTitle(self, origText);
            TMP_Text_PopulateTextBackingArray_Orig(self, text, start, length);
        }
        UpdateFont(self);
    }

    DEFINE_HOOK(void, TMP_Text_set_text, (void* self, Il2cppString* value, void* mtd)) {
        if (storyHashtagMeasuring) {
            return TMP_Text_set_text_Orig(self, value, mtd);
        }
        if (storyEpisodeMeasuring) {
            return TMP_Text_set_text_Orig(self, value, mtd);
        }
        if (storyChapterMeasuring) {
            return TMP_Text_set_text_Orig(self, value, mtd);
        }
        DeckPhotoNameWrapOnExit deckPhotoNameWrapOnExit{self};
        FilterSheetCellLabelOnExit filterSheetCellLabelOnExit{self};
        PhotoHeaderTitleOnExit photoHeaderTitleOnExit{self};
        if (!value) {
            return TMP_Text_set_text_Orig(self, value, mtd);
        }
        const std::string origText = value->ToString();
        ProbeTextComponent(self, origText);
        FixPhoneCallingMessageLayout(self, origText);
        std::string phoneSubtitleText;
        if (TryMakePhoneSubtitleTimerText(self, origText, &phoneSubtitleText)) {
            const auto newText = UnityResolve::UnityType::String::New(phoneSubtitleText);
            UpdateFont(self);
            TMP_Text_set_text_Orig(self, newText, mtd);
            UpdateFont(self);
            return;
        }
        std::string transText;
        const bool isStory = IsStoryDialogText(self, origText);
        const bool isTalkBubble = IsHomeTalkBubble(self);
        const bool isLoveBubble = IsLoveMessageBubble(self);
        bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
        if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
        if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
        TryFitCardNameText(self, origText, &transText, hasTrans);
        std::string finalStr = GetStoryEpisodeTitleNewlineFix(self, GetStoryTitleChapterSpacingFix(self, MakeLocalizedText(origText, transText, hasTrans)));

        if (hasTrans || finalStr != origText || HasTextLayoutMarker(finalStr) || isStory || isTalkBubble || isLoveBubble) {
            ApplyTextLayoutMarkers(self, finalStr);
            FitStoryEpisodeTitle(self, finalStr);
            if (isStory) {
                EnableStoryDialogText(self, origText, finalStr);
            } else if (isTalkBubble) {
                FitHomeTalkBubble(self);
            } else if (isLoveBubble) {
                FitLoveMessageBubble(self, finalStr);
            } else {
                EnableTextAutoFit(self, origText, finalStr);
            }
            const auto newText = UnityResolve::UnityType::String::New(finalStr);
            UpdateFont(self);
            TMP_Text_set_text_Orig(self, newText, mtd);
            UpdateFont(self);
            return;
        }
        if (Config::textTest) {
            TMP_Text_set_text_Orig(self, UnityResolve::UnityType::String::New("[TT]" + origText), mtd);
        }
        else {
            // Passthrough set of the label: fit with the original text so a
            // reused title never keeps the previous title's shrink/wrap.
            FitStoryEpisodeTitle(self, origText);
            TMP_Text_set_text_Orig(self, value, mtd);
        }
        UpdateFont(self);
    }

    DEFINE_HOOK(void, TMP_Text_SetText_1, (void* self, Il2cppString* sourceText, void* mtd)) {
        if (storyHashtagMeasuring) {
            return TMP_Text_SetText_1_Orig(self, sourceText, mtd);
        }
        if (storyEpisodeMeasuring) {
            return TMP_Text_SetText_1_Orig(self, sourceText, mtd);
        }
        if (storyChapterMeasuring) {
            return TMP_Text_SetText_1_Orig(self, sourceText, mtd);
        }
        DeckPhotoNameWrapOnExit deckPhotoNameWrapOnExit{self};
        FilterSheetCellLabelOnExit filterSheetCellLabelOnExit{self};
        PhotoHeaderTitleOnExit photoHeaderTitleOnExit{self};
        if (!sourceText) {
            return TMP_Text_SetText_1_Orig(self, sourceText, mtd);
        }
        const std::string origText = sourceText->ToString();
        ProbeTextComponent(self, origText);
        FixPhoneCallingMessageLayout(self, origText);
        std::string phoneSubtitleText;
        if (TryMakePhoneSubtitleTimerText(self, origText, &phoneSubtitleText)) {
            const auto newText = UnityResolve::UnityType::String::New(phoneSubtitleText);
            UpdateFont(self);
            TMP_Text_SetText_1_Orig(self, newText, mtd);
            UpdateFont(self);
            return;
        }
        std::string transText;
        const bool isStory = IsStoryDialogText(self, origText);
        const bool isTalkBubble = IsHomeTalkBubble(self);
        const bool isLoveBubble = IsLoveMessageBubble(self);
        bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
        if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
        if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
        TryFitCardNameText(self, origText, &transText, hasTrans);
        std::string finalStr = GetStoryEpisodeTitleNewlineFix(self, GetStoryTitleChapterSpacingFix(self, MakeLocalizedText(origText, transText, hasTrans)));

        if (hasTrans || finalStr != origText || HasTextLayoutMarker(finalStr) || isStory || isTalkBubble || isLoveBubble) {
            ApplyTextLayoutMarkers(self, finalStr);
            FitStoryEpisodeTitle(self, finalStr);
            if (isStory) {
                EnableStoryDialogText(self, origText, finalStr);
            } else if (isTalkBubble) {
                FitHomeTalkBubble(self);
            } else if (isLoveBubble) {
                FitLoveMessageBubble(self, finalStr);
            } else {
                EnableTextAutoFit(self, origText, finalStr);
            }
            const auto newText = UnityResolve::UnityType::String::New(finalStr);
            UpdateFont(self);
            TMP_Text_SetText_1_Orig(self, newText, mtd);
            UpdateFont(self);
            return;
        }
        if (Config::textTest) {
            TMP_Text_SetText_1_Orig(self, UnityResolve::UnityType::String::New("[T1]" + origText), mtd);
        }
        else {
            // Passthrough set of the label: fit with the original text so a
            // reused title never keeps the previous title's shrink/wrap.
            FitStoryEpisodeTitle(self, origText);
            TMP_Text_SetText_1_Orig(self, sourceText, mtd);
        }
        UpdateFont(self);
    }

    DEFINE_HOOK(void, TMP_Text_SetText_2, (void* self, Il2cppString* sourceText, bool syncTextInputBox, void* mtd)) {
        if (storyHashtagMeasuring) {
            return TMP_Text_SetText_2_Orig(self, sourceText, syncTextInputBox, mtd);
        }
        if (storyEpisodeMeasuring) {
            return TMP_Text_SetText_2_Orig(self, sourceText, syncTextInputBox, mtd);
        }
        if (storyChapterMeasuring) {
            return TMP_Text_SetText_2_Orig(self, sourceText, syncTextInputBox, mtd);
        }
        DeckPhotoNameWrapOnExit deckPhotoNameWrapOnExit{self};
        FilterSheetCellLabelOnExit filterSheetCellLabelOnExit{self};
        PhotoHeaderTitleOnExit photoHeaderTitleOnExit{self};
		if (!sourceText) {
			return TMP_Text_SetText_2_Orig(self, sourceText, syncTextInputBox, mtd);
		}
		const std::string origText = sourceText->ToString();
        ProbeTextComponent(self, origText);
        FixPhoneCallingMessageLayout(self, origText);
        std::string phoneSubtitleText;
        if (TryMakePhoneSubtitleTimerText(self, origText, &phoneSubtitleText)) {
            const auto newText = UnityResolve::UnityType::String::New(phoneSubtitleText);
            UpdateFont(self);
            TMP_Text_SetText_2_Orig(self, newText, syncTextInputBox, mtd);
            UpdateFont(self);
            return;
        }
		std::string transText;
        const bool isStory = IsStoryDialogText(self, origText);
        const bool isTalkBubble = IsHomeTalkBubble(self);
        const bool isLoveBubble = IsLoveMessageBubble(self);
        bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
        if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
        if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
        TryFitCardNameText(self, origText, &transText, hasTrans);
        std::string finalStr = GetStoryEpisodeTitleNewlineFix(self, GetStoryTitleChapterSpacingFix(self, MakeLocalizedText(origText, transText, hasTrans)));

		if (hasTrans || finalStr != origText || HasTextLayoutMarker(finalStr) || isStory || isTalkBubble || isLoveBubble) {
            ApplyTextLayoutMarkers(self, finalStr);
            if (GetUnityObjectName(self) == "StoryEpisodeTitle")
                FitStoryEpisodeTitle(self, finalStr);
            if (isStory) {
                EnableStoryDialogText(self, origText, finalStr);
            } else if (isTalkBubble) {
                FitHomeTalkBubble(self);
            } else if (isLoveBubble) {
                FitLoveMessageBubble(self, finalStr);
            } else {
                EnableTextAutoFit(self, origText, finalStr);
            }
			const auto newText = UnityResolve::UnityType::String::New(finalStr);
			UpdateFont(self);
			TMP_Text_SetText_2_Orig(self, newText, syncTextInputBox, mtd);
            UpdateFont(self);
            return;
		}
		if (Config::textTest) {
			TMP_Text_SetText_2_Orig(self, UnityResolve::UnityType::String::New("[TS]" + sourceText->ToString()), syncTextInputBox, mtd);
		}
		else {
			// Passthrough set of the label: fit with the original text so a
			// reused title never keeps the previous title's shrink/wrap.
			FitStoryEpisodeTitle(self, origText);
			TMP_Text_SetText_2_Orig(self, sourceText, syncTextInputBox, mtd);
		}
		UpdateFont(self);
    }

    DEFINE_HOOK(void, TextMeshProUGUI_Awake, (void* self, void* method)) {
        // Log::InfoFmt("TextMeshProUGUI_Awake at %p, self at %p", TextMeshProUGUI_Awake_Orig, self);

        const auto TMP_Text_klass = Il2cppUtils::GetClass("Unity.TextMeshPro.dll",
                                                                     "TMPro", "TMP_Text");
        const auto get_Text_method = TMP_Text_klass->Get<UnityResolve::Method>("get_text");
        const auto set_Text_method = TMP_Text_klass->Get<UnityResolve::Method>("set_text");
        static auto backingStringDirtyField = TMP_Text_klass->Get<UnityResolve::Field>("m_IsTextBackingStringDirty");
        if (!backingStringDirtyField) {
            TextMeshProUGUI_Awake_Orig(self, method);
            UpdateFont(self);
            return;
        }
        bool centerAfterAwake = false;
        const bool backingStringWasDirty = Il2cppUtils::ClassGetFieldValue<bool>(self, backingStringDirtyField);
        const auto currText = get_Text_method->Invoke<UnityResolve::UnityType::String*>(self);
        Il2cppUtils::ClassSetFieldValue(self, backingStringDirtyField, backingStringWasDirty);
        if (currText) {
            //Log::InfoFmt("TextMeshProUGUI_Awake: %s", currText->ToString().c_str());
            std::string transText;
            bool hasTrans = GetGenericTextJoinFix(currText->ToString(), &transText);
            if (TryMakeVenusRewardButtonText(self, currText->ToString(), &transText)) hasTrans = true;
            if (TryMakePhotoDevelopingText(self, currText->ToString(), &transText)) hasTrans = true;
            TryFitCardNameText(self, currText->ToString(), &transText, hasTrans);
            std::string finalStr = MakeLocalizedText(currText->ToString(), transText, hasTrans);

            if (hasTrans || finalStr != currText->ToString() || HasTextLayoutMarker(finalStr)) {
                centerAfterAwake = ApplyTextLayoutMarkers(self, finalStr);
                EnableTextAutoFit(self, currText->ToString(), finalStr);
                if (Config::textTest) {
                    set_Text_method->Invoke<void>(self, UnityResolve::UnityType::String::New("[TA]" + finalStr));
                }
                else {
                    set_Text_method->Invoke<void>(self, UnityResolve::UnityType::String::New(finalStr));
                }
            }
        }

        TextMeshProUGUI_Awake_Orig(self, method);
        UpdateFont(self);
        if (centerAfterAwake) ApplyCenterTextLayout(self);
    }

    // TMP_FontAsset.Awake: UABEA로 교체한 'SourceSansPro-Regular' 에셋 캡처
    DEFINE_HOOK(void, TMP_FontAsset_Awake, (void* self)) {
        TrackObservedFontAsset(self);
        if (Config::replaceFont && Config::useRuntimeKoreanFont) {
            InjectKoreanFallbackIntoFontAsset(self, "TMP_FontAsset.Awake.before");
        }
        TMP_FontAsset_Awake_Orig(self);

        if (!Config::replaceFont) return;

        static auto get_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll",
                                                      "UnityEngine", "Object", "get_name");
        static auto get_sourceFontFile = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro",
                                                                "TMP_FontAsset", "get_sourceFontFile");
        auto nameStr = get_name->Invoke<Il2cppString*>(self);
        if (!nameStr) return;

        const std::string name = nameStr->ToString();
        Log::InfoFmt("[Font] TMP_FontAsset loaded: %s", name.c_str());

        if (name == "SourceSansPro-Regular SDF") {
            sourceSansProAsset = self;
            ActivateKoreanFont();
        } else if (name == "Solis-MK5 SDF" && !solisFontAsset) {
            solisFontAsset = self;
            Log::InfoFmt("[Font] Captured Solis-MK5 SDF as FaceInfo base");
            ActivateKoreanFont();
        }

        if (Config::useRuntimeKoreanFont) {
            InjectKoreanFallbackIntoFontAsset(self, "TMP_FontAsset.Awake.after");
        }
    }

    // Legacy UnityEngine.UI.Text hook (non-TMP UI such as gifts/mail)
    DEFINE_HOOK(void, UIText_set_text, (void* self, Il2cppString* value)) {
        if (storyHashtagMeasuring) {
            return UIText_set_text_Orig(self, value);
        }
        if (storyChapterMeasuring) {
            return UIText_set_text_Orig(self, value);
        }
        if (!value) {
            return UIText_set_text_Orig(self, value);
        }
        const std::string origText = value->ToString();
        ProbeTextComponent(self, origText);
        std::string transText;
        const bool isStory = IsStoryDialogText(self, origText);
        bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
        if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
        if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
        TryFitCardNameText(self, origText, &transText, hasTrans);
        std::string finalStr = MakeLocalizedText(origText, transText, hasTrans);

        if (hasTrans || finalStr != origText) {
            EnableLegacyTextAutoFit(self);
            const auto newText = UnityResolve::UnityType::String::New(finalStr);
            return UIText_set_text_Orig(self, newText);
        }
        // Episode detail sheet may use legacy Text: same path gate as TMP.
        {
            const auto klass = Il2cppUtils::get_class_from_instance(self);
            if (klass && klass->name && strcmp(klass->name, "Text") == 0) {
                const std::string p = GetUnityComponentPath(self);
                if (p.find("StoryFullScreenLoading/Root/Layout/") != std::string::npos &&
                    (p.find("component=Title]") != std::string::npos ||
                     p.find("component=Description]") != std::string::npos)) {
                    EnableLegacyTextAutoFit(self);
                }
            }
        }
        if (Config::textTest) {
            UIText_set_text_Orig(self, UnityResolve::UnityType::String::New("[UI]" + origText));
        }
        else {
            UIText_set_text_Orig(self, value);
        }
    }

    // TMP_Text.SetCharArray(char[], int, int) — 선물함 설명 문구는 이 경로를 통해 설정합니다.
    DEFINE_HOOK(void, TMP_Text_SetCharArray, (void* self, void* charArray, int start, int count, void* mtd)) {
        if (storyHashtagMeasuring) {
            TMP_Text_SetCharArray_Orig(self, charArray, start, count, mtd);
            return;
        }
        if (storyEpisodeMeasuring) {
            TMP_Text_SetCharArray_Orig(self, charArray, start, count, mtd);
            return;
        }
        if (storyChapterMeasuring) {
            TMP_Text_SetCharArray_Orig(self, charArray, start, count, mtd);
            return;
        }
        DeckPhotoNameWrapOnExit deckPhotoNameWrapOnExit{self};
        FilterSheetCellLabelOnExit filterSheetCellLabelOnExit{self};
        PhotoHeaderTitleOnExit photoHeaderTitleOnExit{self};
        bool origTextDecoded = false;
        std::string origText;
        if (charArray && start >= 0 && count > 0) {
            // IL2CPP char[] elements are uint16_t (UTF-16)
            auto arr = reinterpret_cast<UnityResolve::UnityType::Array<uint16_t>*>(charArray);
            // Bounds check: ensure start+count does not exceed array length
            if (static_cast<uintptr_t>(start + count) <= arr->max_length) {
                auto rawData = arr->GetData();
                if (rawData) {
                    // rawData is uintptr_t (byte address), each char16_t takes 2 bytes
                    // Must use start * sizeof(char16_t) instead of + start (otherwise offset is halved)
                    const std::u16string u16(
                        reinterpret_cast<const char16_t*>(rawData + static_cast<uintptr_t>(start) * sizeof(char16_t)),
                        static_cast<size_t>(count));
                    origText = Misc::ToUTF8(u16);
                    origTextDecoded = true;
                    ProbeTextComponent(self, origText);
                    std::string phoneSubtitleText;
                    if (TryMakePhoneSubtitleTimerText(self, origText, &phoneSubtitleText)) {
                        UpdateFont(self);
                        TMP_Text_set_text_Orig(self, Il2cppString::New(phoneSubtitleText), nullptr);
                        UpdateFont(self);
                        return;
                    }

                    std::string transText;
                    const bool isStory = IsStoryDialogText(self, origText);
                    const bool isTalkBubble = IsHomeTalkBubble(self);
                    const bool isLoveBubble = IsLoveMessageBubble(self);
                    bool hasTrans = GetGenericTextJoinFix(origText, &transText, !isStory);
                    if (TryMakeVenusRewardButtonText(self, origText, &transText)) hasTrans = true;
                    if (TryMakePhotoDevelopingText(self, origText, &transText)) hasTrans = true;
                    TryFitCardNameText(self, origText, &transText, hasTrans);
                    std::string finalStr = GetStoryEpisodeTitleNewlineFix(self, GetStoryTitleChapterSpacingFix(self, MakeLocalizedText(origText, transText, hasTrans)));

                    if (hasTrans || finalStr != origText || HasTextLayoutMarker(finalStr) || isStory || isTalkBubble || isLoveBubble) {
                        ApplyTextLayoutMarkers(self, finalStr);
                        if (GetUnityObjectName(self) == "StoryEpisodeTitle")
                            FitStoryEpisodeTitle(self, finalStr);
                        if (isStory) {
                            EnableStoryDialogText(self, origText, finalStr);
                        } else if (isTalkBubble) {
                            FitHomeTalkBubble(self);
                        } else if (isLoveBubble) {
                            FitLoveMessageBubble(self, finalStr);
                        } else {
                            EnableTextAutoFit(self, origText, finalStr);
                        }
                        UpdateFont(self);
                        TMP_Text_set_text_Orig(self, Il2cppString::New(finalStr), nullptr);
                        UpdateFont(self);
                        return;
                    }
                    if (Config::textTest) {
                        UpdateFont(self);
                        TMP_Text_set_text_Orig(self, Il2cppString::New("[CA]" + origText), nullptr);
                        UpdateFont(self);
                        return;
                    }
                }
            }
            // Passthrough set of the label: fit with the original text so a
            // reused title never keeps the previous title's shrink/wrap.
            if (origTextDecoded) {
                FitStoryEpisodeTitle(self, origText);
            }
        }
        TMP_Text_SetCharArray_Orig(self, charArray, start, count, mtd);
    }

    DEFINE_HOOK(void, TextField_set_value, (void* self, Il2cppString* value)) {
        if (value) {
            ProbeTextComponent(self, value->ToString());
            std::string transText;
            if (GetGenericTextJoinFix(value->ToString(), &transText)) {
                transText = FixLigature(std::move(transText));
                Local::DumpRemainingJapaneseText(transText);
                return TextField_set_value_Orig(self, UnityResolve::UnityType::String::New(transText));
            }
        }
        if (value) {
            Local::DumpRemainingJapaneseText(value->ToString());
        }
        TextField_set_value_Orig(self, value);
    }

    // Unused Hook
    DEFINE_HOOK(void, EffectGroup_ctor, (void* self, void* mtd)) {
        // auto self_klass = Il2cppUtils::get_class_from_instance(self);
        // Log::DebugFmt("EffectGroup_ctor: self: %s::%s", self_klass->namespaze, self_klass->name);
        EffectGroup_ctor_Orig(self, mtd);
    }

    // Used for MasterDB localization
    DEFINE_HOOK(void, MessageExtensions_MergeFrom, (void* message, void* span, void* mtd)) {
        MessageExtensions_MergeFrom_Orig(message, span, mtd);
        if (message) {
            auto ret_klass = Il2cppUtils::get_class_from_instance(message);
            if (ret_klass) {
                const std::string tableName = ret_klass->name ? ret_klass->name : "<unknown>";
                if (Config::debugMasterDbLog) {
                    static std::unordered_set<std::string> loggedMasterTables;
                    if (loggedMasterTables.insert(tableName).second) {
                        Log::DebugFmt("ResourceDebug[MasterDB]: table=%s", tableName.c_str());
                    }
                }
                MasterLocal::LocalizeMasterItem(message, tableName);
            }
        }
    }

    DEFINE_HOOK(Il2cppString*, OctoCaching_GetResourceFileName, (void* data, void* method)) {
        auto ret = OctoCaching_GetResourceFileName_Orig(data, method);
        //Log::DebugFmt("OctoCaching_GetResourceFileName: %s", ret->ToString().c_str());
        return ret;
    }

    std::unordered_map<std::string, void*> sprite_cache;
    std::unordered_map<std::string, void*> texture_cache;

    std::unordered_set<std::string> sprite_negative_cache;
    thread_local bool applying_image_replacement = false;

    bool IsUnityObjectAlive(void* obj) {
        if (!obj) return false;
        return IsNativeObjectAlive(obj);
    }

    void MarkReplacementAssetPersistent(void* obj) {
        if (!obj || !IsUnityObjectAlive(obj)) return;
        static auto set_hide_flags = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_hideFlags", {"UnityEngine.HideFlags"});
        if (set_hide_flags) {
            constexpr int DontUnloadUnusedAsset = 32;
            set_hide_flags->Invoke<void>(obj, DontUnloadUnusedAsset);
        }
    }

    void* GetAliveCachedAsset(std::unordered_map<std::string, void*>& cache, const std::string& name) {
        auto it = cache.find(name);
        if (it == cache.end()) return nullptr;
        if (IsUnityObjectAlive(it->second)) return it->second;
        cache.erase(it);
        return nullptr;
    }

    // Returns nullptr when Object.set_name cannot be used.
    UnityResolve::Method* GetObjectSetNameMethod() {
        static auto set_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "set_name",
                                                      {"System.String"});
        return set_name && set_name->address ? set_name : nullptr;
    }

    bool SetObjectName(void* obj, const std::string& name) {
        const auto set_name = GetObjectSetNameMethod();
        if (!set_name || !IsUnityObjectAlive(obj)) return false;
        const auto nameStr = Il2cppString::New(name);
        if (!nameStr) return false;
        // Root the new string until the managed call has read it.
        const auto nameHandle = UnityResolve::Invoke<uint32_t>("il2cpp_gchandle_new", static_cast<void*>(nameStr), true);
        void* args[] = {nameStr};
        void* exception = nullptr;
        UnityResolve::Invoke<void*>("il2cpp_runtime_invoke", set_name->address, obj, args, &exception);
        if (nameHandle) UnityResolve::Invoke<void>("il2cpp_gchandle_free", nameHandle);
        return !exception;
    }

    std::string GetObjectName(void* obj) {
        if (!obj) return "";
        static auto is_native_object_alive = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Object", "IsNativeObjectAlive");
        if (!is_native_object_alive) return "";
        void* alive_args[] = {obj};
        void* exception = nullptr;
        auto alive_boxed = UnityResolve::Invoke<void*>("il2cpp_runtime_invoke",
                is_native_object_alive->address, nullptr, alive_args, &exception);
        if (exception || !alive_boxed) return "";
        auto alive = UnityResolve::Invoke<uint8_t*>("il2cpp_object_unbox", alive_boxed);
        if (!alive || !*alive) return "";
        static auto get_name = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "get_name");
        if (!get_name) return "";
        exception = nullptr;
        auto nameStr = UnityResolve::Invoke<Il2cppString*>("il2cpp_runtime_invoke",
                get_name->address, obj, static_cast<void**>(nullptr), &exception);
        if (exception || !nameStr) return "";
        std::string name = nameStr->ToString();
        const std::string cloneSuffix = "(Clone)";
        if (name.length() >= cloneSuffix.length() && 
            name.compare(name.length() - cloneSuffix.length(), cloneSuffix.length(), cloneSuffix) == 0) {
            name = name.substr(0, name.length() - cloneSuffix.length());
        }
        return name;
    }

    void* GetAudioSourceClip(void* source) {
        if (!source || !IsUnityObjectAlive(source)) return nullptr;
        static auto get_clip = Il2cppUtils::GetMethod("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "get_clip");
        if (!get_clip) return nullptr;
        return get_clip->Invoke<void*>(source);
    }

    float GetAudioClipLength(void* clip) {
        if (!clip || !IsUnityObjectAlive(clip)) return 0.0f;
        static auto get_length = Il2cppUtils::GetMethod("UnityEngine.AudioModule.dll", "UnityEngine", "AudioClip", "get_length");
        if (!get_length) return 0.0f;
        return get_length->Invoke<float>(clip);
    }

    float GetAudioSourceTime(void* source) {
        if (!source || !IsUnityObjectAlive(source)) return -1.0f;
        static auto get_time = Il2cppUtils::GetMethod("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "get_time");
        if (!get_time) return -1.0f;
        return get_time->Invoke<float>(source);
    }
    void LogAudioDebug(const char* source, void* audioSource, void* clip, float volumeScale = -1.0f, float delay = -1.0f) {
        if (!Config::debugAudioLog) return;
        if (!clip) clip = GetAudioSourceClip(audioSource);

        const auto sourceName = GetObjectName(audioSource);
        const auto clipName = GetObjectName(clip);
        const auto clipLength = GetAudioClipLength(clip);
        Log::DebugFmt("ResourceDebug[Audio.%s]: source=%s clip=%s length=%.3f volume=%.3f delay=%.3f",
                      source,
                      sourceName.empty() ? "<unknown>" : sourceName.c_str(),
                      clipName.empty() ? "<none>" : clipName.c_str(),
                      clipLength,
                      volumeScale,
                      delay);
    }

    struct PhoneSubtitleLine {
        int line{};
        float time{};
        std::string text{};
    };

    std::unordered_map<std::string, std::vector<PhoneSubtitleLine>> phoneSubtitles{};
    bool phoneSubtitlesLoaded = false;

    void* subtitleCanvasObject = nullptr;
    void* subtitleTextObject = nullptr;
    void* subtitleTextComponent = nullptr;

    std::string DecodeSubtitleText(std::string text) {
        size_t pos = 0;
        while ((pos = text.find("\\n", pos)) != std::string::npos) {
            text.replace(pos, 2, "\n");
            pos += 1;
        }
        return text;
    }

    void LoadPhoneSubtitles() {
        if (phoneSubtitlesLoaded) return;
        phoneSubtitlesLoaded = true;

        const auto subtitlePath = Local::GetBasePath() / "local-files" / "phoneSubtitles.json";
        try {
            if (!std::filesystem::exists(subtitlePath)) {
                Log::InfoFmt("PhoneSubtitle: %s not found", subtitlePath.string().c_str());
                return;
            }

            std::ifstream file(subtitlePath);
            std::string fileContent((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const auto jsonData = nlohmann::json::parse(fileContent);
            for (auto it = jsonData.begin(); it != jsonData.end(); ++it) {
                if (!it.value().is_array()) continue;

                std::vector<PhoneSubtitleLine> lines{};
                for (const auto& item : it.value()) {
                    if (!item.contains("time") || !item.contains("text")) continue;
                    PhoneSubtitleLine line{};
                    line.line = item.value("line", 0);
                    line.time = item.value("time", 0.0f);
                    line.text = DecodeSubtitleText(item.value("text", std::string{}));
                    if (!line.text.empty()) lines.emplace_back(std::move(line));
                }

                std::sort(lines.begin(), lines.end(), [](const PhoneSubtitleLine& a, const PhoneSubtitleLine& b) {
                    if (a.time == b.time) return a.line < b.line;
                    return a.time < b.time;
                });

                if (!lines.empty()) phoneSubtitles.emplace(it.key(), std::move(lines));
            }
            Log::InfoFmt("PhoneSubtitle: %zu clips loaded", phoneSubtitles.size());
        } catch (const std::exception& e) {
            Log::ErrorFmt("PhoneSubtitle: failed to load %s: %s", subtitlePath.string().c_str(), e.what());
        }
    }

    float GetRealtimeSinceStartup() {
        static auto get_realtimeSinceStartup = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Time", "get_realtimeSinceStartup");
        if (!get_realtimeSinceStartup) return 0.0f;
        return get_realtimeSinceStartup->Invoke<float>();
    }

    void* GetSystemTypeObject(const char* assemblyName, const char* nameSpaceName, const char* className) {
        auto klass = Il2cppUtils::GetClass(assemblyName, nameSpaceName, className);
        if (!klass || !klass->address) return nullptr;
        // GetClass returns the UnityResolve wrapper; il2cpp wants the raw Il2CppClass*.
        auto type = UnityResolve::Invoke<void*>("il2cpp_class_get_type", klass->address);
        if (!type) return nullptr;
        return UnityResolve::Invoke<void*>("il2cpp_type_get_object", type);
    }

    void* CreateGameObject(const std::string& name) {
        auto klass = Il2cppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject");
        if (!klass) return nullptr;
        // klass is the UnityResolve wrapper; New() passes its raw Il2CppClass to il2cpp_object_new.
        auto obj = klass->New<void>();
        if (!obj) return nullptr;
        UnityResolve::UnityType::GameObject::Create(static_cast<UnityResolve::UnityType::GameObject*>(obj), name);
        return obj;
    }

    void* AddComponentByType(void* gameObject, const char* assemblyName, const char* nameSpaceName, const char* className) {
        if (!gameObject) return nullptr;
        static auto AddComponent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "AddComponent", {"System.Type"});
        if (!AddComponent) return nullptr;
        auto typeObject = GetSystemTypeObject(assemblyName, nameSpaceName, className);
        if (!typeObject) return nullptr;
        return AddComponent->Invoke<void*>(gameObject, typeObject);
    }

    void* GetGameObjectTransform(void* gameObject) {
        if (!gameObject) return nullptr;
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_transform");
        if (!get_transform) return nullptr;
        return get_transform->Invoke<void*>(gameObject);
    }

    void SetGameObjectActive(void* gameObject, bool active) {
        if (!gameObject || !IsUnityObjectAlive(gameObject)) return;
        static auto set_active = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "SetActive", {"System.Boolean"});
        if (set_active) set_active->Invoke<void>(gameObject, active);
    }

    void DontDestroyOnLoad(void* obj) {
        if (!obj) return;
        static auto DontDestroyOnLoadMethod = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "DontDestroyOnLoad", {"UnityEngine.Object"});
        if (DontDestroyOnLoadMethod) DontDestroyOnLoadMethod->Invoke<void>(obj);
    }

    void SetRectTransform(void* transform, UnityResolve::UnityType::Vector2 anchorMin,
                          UnityResolve::UnityType::Vector2 anchorMax, UnityResolve::UnityType::Vector2 pivot,
                          UnityResolve::UnityType::Vector2 anchoredPosition, UnityResolve::UnityType::Vector2 sizeDelta) {
        if (!transform) return;
        static auto set_anchorMin = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchorMin", {"UnityEngine.Vector2"});
        static auto set_anchorMax = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchorMax", {"UnityEngine.Vector2"});
        static auto set_pivot = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_pivot", {"UnityEngine.Vector2"});
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        static auto set_sizeDelta = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});
        if (set_anchorMin) set_anchorMin->Invoke<void>(transform, anchorMin);
        if (set_anchorMax) set_anchorMax->Invoke<void>(transform, anchorMax);
        if (set_pivot) set_pivot->Invoke<void>(transform, pivot);
        if (set_anchoredPosition) set_anchoredPosition->Invoke<void>(transform, anchoredPosition);
        if (set_sizeDelta) set_sizeDelta->Invoke<void>(transform, sizeDelta);
    }

    bool EnsurePhoneSubtitleOverlay() {
        if (subtitleCanvasObject && IsUnityObjectAlive(subtitleCanvasObject) &&
            subtitleTextComponent && IsUnityObjectAlive(subtitleTextComponent)) {
            return true;
        }

        subtitleCanvasObject = CreateGameObject("HoshimiPhoneSubtitleCanvas");
        if (!subtitleCanvasObject) return false;
        auto canvas = AddComponentByType(subtitleCanvasObject, "UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
        if (!canvas) return false;
        AddComponentByType(subtitleCanvasObject, "UnityEngine.UI.dll", "UnityEngine.UI", "CanvasScaler");
        AddComponentByType(subtitleCanvasObject, "UnityEngine.UI.dll", "UnityEngine.UI", "GraphicRaycaster");

        static auto Canvas_set_renderMode = Il2cppUtils::GetMethod("UnityEngine.UIModule.dll", "UnityEngine", "Canvas", "set_renderMode", {"UnityEngine.RenderMode"});
        static auto Canvas_set_sortingOrder = Il2cppUtils::GetMethod("UnityEngine.UIModule.dll", "UnityEngine", "Canvas", "set_sortingOrder", {"System.Int32"});
        if (Canvas_set_renderMode) Canvas_set_renderMode->Invoke<void>(canvas, 0);
        if (Canvas_set_sortingOrder) Canvas_set_sortingOrder->Invoke<void>(canvas, 32767);
        DontDestroyOnLoad(subtitleCanvasObject);

        subtitleTextObject = CreateGameObject("HoshimiPhoneSubtitleText");
        if (!subtitleTextObject) return false;
        subtitleTextComponent = AddComponentByType(subtitleTextObject, "Unity.TextMeshPro.dll", "TMPro", "TextMeshProUGUI");
        if (!subtitleTextComponent) return false;

        auto canvasTransform = GetGameObjectTransform(subtitleCanvasObject);
        auto textTransform = GetGameObjectTransform(subtitleTextObject);
        static auto Transform_SetParent = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "SetParent", {"UnityEngine.Transform", "System.Boolean"});
        if (Transform_SetParent && textTransform && canvasTransform) Transform_SetParent->Invoke<void>(textTransform, canvasTransform, false);

        SetRectTransform(textTransform,
                         UnityResolve::UnityType::Vector2(0.0f, 0.0f),
                         UnityResolve::UnityType::Vector2(1.0f, 0.0f),
                         UnityResolve::UnityType::Vector2(0.5f, 0.0f),
                         UnityResolve::UnityType::Vector2(0.0f, 86.0f),
                         UnityResolve::UnityType::Vector2(-160.0f, 190.0f));

        static auto set_fontSize = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_fontSize", {"System.Single"});
        static auto set_alignment = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_alignment", {"TMPro.TextAlignmentOptions"});
        static auto set_richText = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_richText", {"System.Boolean"});
        static auto set_color = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_color", {"UnityEngine.Color"});
        static auto set_enableWordWrapping = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_enableWordWrapping", {"System.Boolean"});
        static auto set_raycastTarget = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Graphic", "set_raycastTarget", {"System.Boolean"});
        if (set_fontSize) set_fontSize->Invoke<void>(subtitleTextComponent, 30.0f);
        if (set_alignment) set_alignment->Invoke<void>(subtitleTextComponent, 514);
        if (set_color) set_color->Invoke<void>(subtitleTextComponent, UnityResolve::UnityType::Color(1.0f, 1.0f, 1.0f, 1.0f));
        if (set_enableWordWrapping) set_enableWordWrapping->Invoke<void>(subtitleTextComponent, true);
        if (set_raycastTarget) set_raycastTarget->Invoke<void>(subtitleTextComponent, false);
        UpdateFont(subtitleTextComponent);
        SetGameObjectActive(subtitleCanvasObject, false);
        return true;
    }

    void SetPhoneSubtitleText(const std::string& text) {
        if (!EnsurePhoneSubtitleOverlay()) return;
        static auto set_text = Il2cppUtils::GetMethod("Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_text");
        if (set_text) set_text->Invoke<void>(subtitleTextComponent, Il2cppString::New(text));
        SetGameObjectActive(subtitleCanvasObject, !text.empty());
    }

    void ClearPhoneSubtitle() {
        SetPhoneCallLayoutShift(nullptr, false);
        activePhoneSubtitle.active = false;
        activePhoneSubtitle.currentIndex = -1;
        currentPhoneSubtitleText.clear();
    }

    void TryStartPhoneSubtitle(void* audioSource, void* clip, float delaySeconds = 0.0f) {
        if (!Config::usePhoneSubtitles) {
            ClearPhoneSubtitle();
            return;
        }
        if (!clip) clip = GetAudioSourceClip(audioSource);
        const auto clipName = GetObjectName(clip);
        if (!clipName.starts_with("sud_vo_phone")) return;

        LoadPhoneSubtitles();
        auto it = phoneSubtitles.find(clipName);
        if (it == phoneSubtitles.end()) {
            if (Config::debugAudioLog) Log::DebugFmt("ResourceDebug[PhoneSubtitle]: clip=%s result=no_subtitle_data", clipName.c_str());
            ClearPhoneSubtitle();
            return;
        }

        activePhoneSubtitle.active = true;
        activePhoneSubtitle.source = audioSource;
        activePhoneSubtitle.clipName = clipName;
        activePhoneSubtitle.startTime = GetRealtimeSinceStartup() + std::max(0.0f, delaySeconds);
        activePhoneSubtitle.clipLength = GetAudioClipLength(clip);
        activePhoneSubtitle.currentIndex = -1;
        if (Config::debugAudioLog) Log::DebugFmt("ResourceDebug[PhoneSubtitle]: clip=%s result=start lines=%zu", clipName.c_str(), it->second.size());
    }

    void UpdatePhoneSubtitleOverlay() {
        if (!Config::usePhoneSubtitles) {
            if (activePhoneSubtitle.active || !currentPhoneSubtitleText.empty()) ClearPhoneSubtitle();
            return;
        }
        if (!activePhoneSubtitle.active) return;
        auto it = phoneSubtitles.find(activePhoneSubtitle.clipName);
        if (it == phoneSubtitles.end() || it->second.empty()) {
            ClearPhoneSubtitle();
            return;
        }

        const float realtimeElapsed = GetRealtimeSinceStartup() - activePhoneSubtitle.startTime;
        if (realtimeElapsed < 0.0f) {
            currentPhoneSubtitleText.clear();
            return;
        }

        if (activePhoneSubtitle.clipLength > 0.0f && realtimeElapsed > activePhoneSubtitle.clipLength + 1.5f) {
            ClearPhoneSubtitle();
            return;
        }

        const float audioElapsed = GetAudioSourceTime(activePhoneSubtitle.source);
        const float elapsed = audioElapsed >= 0.0f ? audioElapsed : realtimeElapsed;

        const auto& lines = it->second;
        int nextIndex = -1;
        for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
            if (lines[i].time <= elapsed) nextIndex = i;
            else break;
        }

        if (nextIndex < 0) {
            currentPhoneSubtitleText.clear();
            return;
        }
        if (nextIndex != activePhoneSubtitle.currentIndex) {
            activePhoneSubtitle.currentIndex = nextIndex;
            currentPhoneSubtitleText = lines[nextIndex].text;
        }
    }
    DEFINE_HOOK(void, AudioSource_Play, (void* self)) {
        LogAudioDebug("Play", self, nullptr);
        TryStartPhoneSubtitle(self, nullptr);
        AudioSource_Play_Orig(self);
    }

    DEFINE_HOOK(void, AudioSource_Play_UInt64, (void* self, uint64_t delay)) {
        LogAudioDebug("PlayUInt64", self, nullptr, -1.0f, static_cast<float>(delay));
        TryStartPhoneSubtitle(self, nullptr);
        AudioSource_Play_UInt64_Orig(self, delay);
    }

    DEFINE_HOOK(void, AudioSource_PlayDelayed, (void* self, float delay)) {
        LogAudioDebug("PlayDelayed", self, nullptr, -1.0f, delay);
        TryStartPhoneSubtitle(self, nullptr, delay);
        AudioSource_PlayDelayed_Orig(self, delay);
    }

    DEFINE_HOOK(void, AudioSource_PlayOneShot, (void* self, void* clip, float volumeScale)) {
        LogAudioDebug("PlayOneShot", self, clip, volumeScale);
        TryStartPhoneSubtitle(self, clip);
        AudioSource_PlayOneShot_Orig(self, clip, volumeScale);
    }

    DEFINE_HOOK(void, AudioSource_set_clip, (void* self, void* clip)) {
        LogAudioDebug("set_clip", self, clip);
        AudioSource_set_clip_Orig(self, clip);
    }
    void SetTextureClamp(void* texture) {
        static auto set_wrap_mode = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Texture", "set_wrapMode", {"UnityEngine.TextureWrapMode"});
        if (set_wrap_mode) set_wrap_mode->Invoke<void>(texture, 1);
    }

    void* CreateSpriteFromBytes(const std::vector<uint8_t>& bytes, void* originalSprite) {
        static auto byte_klass = Il2cppUtils::GetClass("mscorlib.dll", "System", "Byte");
        auto il2cpp_bytes = UnityResolve::UnityType::Array<uint8_t>::New(byte_klass, bytes.size());
        std::memcpy(reinterpret_cast<void*>(il2cpp_bytes->GetData()), bytes.data(), bytes.size());

        static auto texture2d_klass = Il2cppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D");
        static auto texture2d_ctor = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", ".ctor", {"System.Int32", "System.Int32"});

        auto tex = texture2d_klass->New<void*>();
        texture2d_ctor->Invoke<void>(tex, 2, 2);
        MarkReplacementAssetPersistent(tex);

        static auto image_conversion_class = Il2cppUtils::GetClass("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion");
        static auto load_image_ptr = reinterpret_cast<bool (*)(void*, void*, bool, void*)>(Il2cppUtils::GetMethodPointer("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion", "LoadImage", {"UnityEngine.Texture2D", "System.Byte[]", "System.Boolean"}));
        bool load_success = false;
        if (load_image_ptr) {
            load_success = load_image_ptr(tex, il2cpp_bytes, false, nullptr);
        } else {
            static auto load_image = image_conversion_class ? image_conversion_class->Get<UnityResolve::Method>("LoadImage", {"UnityEngine.Texture2D", "System.Byte[]"}) : nullptr;
            if (load_image) {
                load_success = load_image->Invoke<bool>(nullptr, tex, il2cpp_bytes);
            }
        }
        if (!load_success) return nullptr;
        SetTextureClamp(tex);

        static auto sprite_klass = Il2cppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Sprite");
        static auto sprite_create = sprite_klass->Get<UnityResolve::Method>("Create", {
                "UnityEngine.Texture2D", "UnityEngine.Rect", "UnityEngine.Vector2", "System.Single",
                "System.UInt32", "UnityEngine.SpriteMeshType", "UnityEngine.Vector4"});

        if (sprite_create) {
            int w = 0, h = 0;
            if (bytes.size() > 24 && bytes[0] == 0x89 && bytes[1] == 0x50 && bytes[2] == 0x4E && bytes[3] == 0x47) {
                w = (bytes[16] << 24) | (bytes[17] << 16) | (bytes[18] << 8) | bytes[19];
                h = (bytes[20] << 24) | (bytes[21] << 16) | (bytes[22] << 8) | bytes[23];
            } else {
                static auto get_width = texture2d_klass->Get<UnityResolve::Method>("get_width");
                static auto get_height = texture2d_klass->Get<UnityResolve::Method>("get_height");
                if (get_width) w = get_width->Invoke<int>(tex);
                if (get_height) h = get_height->Invoke<int>(tex);
            }

            ImageDebugRect originalRect{};
            ImageDebugVector2 originalPivot{};
            ImageDebugVector4 border{};
            float pixelsPerUnit = 100.0f;
            if (originalSprite) {
                using GetRectInjected = void(*)(void*, ImageDebugRect*, void*);
                using GetVector2Injected = void(*)(void*, ImageDebugVector2*, void*);
                using GetVector4Injected = void(*)(void*, ImageDebugVector4*, void*);
                static auto getRect = reinterpret_cast<GetRectInjected>(Il2cppUtils::GetMethodPointer(
                        "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_rect_Injected", {"UnityEngine.Rect&"}));
                static auto getPivot = reinterpret_cast<GetVector2Injected>(Il2cppUtils::GetMethodPointer(
                        "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_pivot_Injected", {"UnityEngine.Vector2&"}));
                static auto getBorder = reinterpret_cast<GetVector4Injected>(Il2cppUtils::GetMethodPointer(
                        "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_border_Injected", {"UnityEngine.Vector4&"}));
                static auto getPixelsPerUnit = Il2cppUtils::GetMethod(
                        "UnityEngine.CoreModule.dll", "UnityEngine", "Sprite", "get_pixelsPerUnit");
                if (getRect) getRect(originalSprite, &originalRect, nullptr);
                if (getPivot) getPivot(originalSprite, &originalPivot, nullptr);
                if (getBorder) getBorder(originalSprite, &border, nullptr);
                if (getPixelsPerUnit) pixelsPerUnit = getPixelsPerUnit->Invoke<float>(originalSprite);
            }

            ImageDebugRect rect{0, 0, static_cast<float>(w), static_cast<float>(h)};
            ImageDebugVector2 pivot{0.5f, 0.5f};
            if (originalRect.width > 0.0f && originalRect.height > 0.0f) {
                pivot.x = originalPivot.x / originalRect.width;
                pivot.y = originalPivot.y / originalRect.height;
            }
            uint32_t extrude = 0;
            int32_t meshType = 0;
            void* args[7] = {tex, &rect, &pivot, &pixelsPerUnit, &extrude, &meshType, &border};
            auto sprite = UnityResolve::Invoke<void*>("il2cpp_runtime_invoke", sprite_create->address, nullptr, args, nullptr);
            MarkReplacementAssetPersistent(sprite);
            return sprite;
        }
        return nullptr;
    }

    void* CreateTextureFromBytes(const std::vector<uint8_t>& bytes) {
        static auto byte_klass = Il2cppUtils::GetClass("mscorlib.dll", "System", "Byte");
        auto il2cpp_bytes = UnityResolve::UnityType::Array<uint8_t>::New(byte_klass, bytes.size());
        std::memcpy(reinterpret_cast<void*>(il2cpp_bytes->GetData()), bytes.data(), bytes.size());

        static auto texture2d_klass = Il2cppUtils::GetClass("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D");
        static auto texture2d_ctor = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", ".ctor", {"System.Int32", "System.Int32"});
        static auto texture2d_ctor_full = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Texture2D", ".ctor",
                                                                 {"System.Int32", "System.Int32", "UnityEngine.TextureFormat", "System.Boolean"});

        auto tex = texture2d_klass->New<void*>();
        if (texture2d_ctor_full) {
            texture2d_ctor_full->Invoke<void>(tex, 2, 2, 4, false);
        } else {
            texture2d_ctor->Invoke<void>(tex, 2, 2);
        }
        MarkReplacementAssetPersistent(tex);

        static auto image_conversion_class = Il2cppUtils::GetClass("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion");
        static auto load_image_ptr = reinterpret_cast<bool (*)(void*, void*, bool, void*)>(Il2cppUtils::GetMethodPointer("UnityEngine.ImageConversionModule.dll", "UnityEngine", "ImageConversion", "LoadImage", {"UnityEngine.Texture2D", "System.Byte[]", "System.Boolean"}));
        static auto load_image_3 = image_conversion_class ? image_conversion_class->Get<UnityResolve::Method>("LoadImage", {"UnityEngine.Texture2D", "System.Byte[]", "System.Boolean"}) : nullptr;
        static auto load_image_2 = image_conversion_class ? image_conversion_class->Get<UnityResolve::Method>("LoadImage", {"UnityEngine.Texture2D", "System.Byte[]"}) : nullptr;

        bool load_success = false;
        if (load_image_ptr) {
            load_success = load_image_ptr(tex, il2cpp_bytes, false, nullptr);
        } else if (load_image_3) {
            load_success = load_image_3->Invoke<bool>(nullptr, tex, il2cpp_bytes, false);
        }
        if (!load_success && load_image_2) {
            load_success = load_image_2->Invoke<bool>(nullptr, tex, il2cpp_bytes);
        }
        if (load_success) SetTextureClamp(tex);
        return load_success ? tex : nullptr;
    }

    void SetImagePreserveAspect(void* self) {
        if (!Config::forceImagePreserveAspect) return;
        static auto set_preserve_aspect = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Image", "set_preserveAspect", {"System.Boolean"});
        if (set_preserve_aspect) set_preserve_aspect->Invoke<void>(self, true);
    }

    // Love ADV "Highlight!" banner: the English pieces (Hi/gh/li/gh/t/!) are narrower than the
    // Japanese slots they replace, which leaves gaps. Slide each slot (letter + outline share a
    // centre x) so the word is packed tightly. Only moves a slot still at its stock position.
    void AdjustLoveChanceSlot(void* self, const std::string& name) {
        int idx = 0;
        if (sscanf(name.c_str(), "chance_line_%d", &idx) != 1 && sscanf(name.c_str(), "chance_%d", &idx) != 1) return;
        if (idx < 1 || idx > 6) return;
        static const float baseX[7] = {0.0f, -193.5f, -99.5f, -14.5f, 71.0f, 166.5f, 229.0f};
        static const float targetX[7] = {0.0f, -164.7f, -70.7f, 2.3f, 78.8f, 174.3f, 200.2f};
        ImageDebugVector2 cur{};
        if (!ReadRectTransformVec2(self, false, &cur)) return;
        if (std::fabs(cur.x - baseX[idx]) > 0.5f) return;
        static auto get_transform = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        if (!get_transform || !set_anchoredPosition) return;
        void* tr = get_transform->Invoke<void*>(self);
        if (!tr) return;
        set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(targetX[idx], cur.y));
        Log::InfoFmt("[LoveChance] %s x %.1f -> %.1f", name.c_str(), cur.x, targetX[idx]);
    }

    bool LoadReplacementImageBytes(const std::string& name, std::vector<uint8_t>* bytes) {
        if (name.empty()) return false;
        return Local::GetResourceBytes(name + ".png", bytes) || Local::GetResourceBytes(name, bytes);
    }

    // Hair and outfit icons from packs (models/icons/<name>.png). They do not depend on
    // Config::replaceImages and win over local-files images. They have their own caches and misses
    // are never remembered, because the files are copied while the game is starting.
    // Each entry holds a strong il2cpp GC handle (il2cpp_gchandle_new with pinned=true) to keep the
    // managed wrapper alive.  Use 0 to mean "no handle".
    std::unordered_map<std::string, uint32_t> pack_icon_sprite_cache;
    std::unordered_map<std::string, uint32_t> pack_icon_texture_cache;

    // Returns the cached sprite for a pack icon name, or nullptr if not cached or dead.
    // Frees the handle and removes the entry if the object is dead.
    void* GetAliveCachedPackIconSprite(const std::string& name) {
        auto it = pack_icon_sprite_cache.find(name);
        if (it == pack_icon_sprite_cache.end()) return nullptr;
        void* obj = UnityResolve::Invoke<void*, uint32_t>("il2cpp_gchandle_get_target", it->second);
        if (obj && IsUnityObjectAlive(obj)) return obj;
        // Dead entry: free handle and remove.
        if (it->second) UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", it->second);
        pack_icon_sprite_cache.erase(it);
        return nullptr;
    }

    // Returns the cached texture for a pack icon name, or nullptr if not cached or dead.
    // Frees the handle and removes the entry if the object is dead.
    void* GetAliveCachedPackIconTexture(const std::string& name) {
        auto it = pack_icon_texture_cache.find(name);
        if (it == pack_icon_texture_cache.end()) return nullptr;
        void* obj = UnityResolve::Invoke<void*, uint32_t>("il2cpp_gchandle_get_target", it->second);
        if (obj && IsUnityObjectAlive(obj)) return obj;
        // Dead entry: free handle and remove.
        if (it->second) UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", it->second);
        pack_icon_texture_cache.erase(it);
        return nullptr;
    }

    bool HasPackIcons() {
        static const auto iconsPath = Local::GetBasePath() / "models" / "icons";
        std::error_code error;
        return std::filesystem::is_directory(iconsPath, error);
    }

    bool LoadPackIconBytes(const std::string& name, std::vector<uint8_t>* bytes) {
        std::ifstream file(Local::GetBasePath() / "models" / "icons" / (name + ".png"), std::ios::binary);
        if (!file.is_open()) return false;
        bytes->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return !file.bad() && !bytes->empty();
    }

    bool IsPackIconName(const std::string& name) {
        return (name.starts_with("img_hair_thumb_") || name.starts_with("img_cos_thumb_")) &&
               name.find('/') == std::string::npos;
    }

    void* GetPackIconSprite(const std::string& name, void* originalSprite) {
        if (!IsPackIconName(name)) return nullptr;
        if (auto cachedSprite = GetAliveCachedPackIconSprite(name)) return cachedSprite;

        std::vector<uint8_t> bytes;
        if (!LoadPackIconBytes(name, &bytes)) return nullptr;
        auto newSprite = CreateSpriteFromBytes(bytes, originalSprite);
        if (newSprite) {
            auto handle = UnityResolve::Invoke<uint32_t>("il2cpp_gchandle_new", newSprite, true);
            if (handle) {
                pack_icon_sprite_cache[name] = handle;
            }
        }
        return newSprite;
    }

    void* GetPackIconTexture(const std::string& name) {
        if (!IsPackIconName(name)) return nullptr;
        if (auto cachedTexture = GetAliveCachedPackIconTexture(name)) return cachedTexture;

        std::vector<uint8_t> bytes;
        if (!LoadPackIconBytes(name, &bytes)) return nullptr;
        auto newTexture = CreateTextureFromBytes(bytes);
        if (newTexture) {
            auto handle = UnityResolve::Invoke<uint32_t>("il2cpp_gchandle_new", newTexture, true);
            if (handle) {
                pack_icon_texture_cache[name] = handle;
            }
        }
        return newTexture;
    }

    void* GetOrCreateReplacementSprite(const std::string& name, void* originalSprite, bool rememberMiss) {
        if (name.empty()) return nullptr;
        if (auto iconSprite = GetPackIconSprite(name, originalSprite)) return iconSprite;
        if (!Config::replaceImages) return nullptr;
        if (rememberMiss && sprite_negative_cache.contains(name)) return nullptr;
        if (auto cachedSprite = GetAliveCachedAsset(sprite_cache, name)) return cachedSprite;

        std::vector<uint8_t> bytes;
        if (!LoadReplacementImageBytes(name, &bytes)) {
            if (rememberMiss) sprite_negative_cache.insert(name);
            return nullptr;
        }

        auto newSprite = CreateSpriteFromBytes(bytes, originalSprite);
        if (newSprite) sprite_cache[name] = newSprite;
        return newSprite;
    }

    void* GetOrCreateReplacementTexture(const std::string& name, bool rememberMiss) {
        if (name.empty()) return nullptr;
        if (auto iconTexture = GetPackIconTexture(name)) return iconTexture;
        if (!Config::replaceImages) return nullptr;
        if (rememberMiss && sprite_negative_cache.contains(name)) return nullptr;
        if (auto cachedTexture = GetAliveCachedAsset(texture_cache, name)) return cachedTexture;

        std::vector<uint8_t> bytes;
        if (!LoadReplacementImageBytes(name, &bytes)) {
            if (rememberMiss) sprite_negative_cache.insert(name);
            return nullptr;
        }

        auto newTexture = CreateTextureFromBytes(bytes);
        if (newTexture) texture_cache[name] = newTexture;
        return newTexture;
    }

    DEFINE_HOOK(void, Graphic_OnEnable, (void* self)) {
        Graphic_OnEnable_Orig(self);
        if (!Config::replaceImages && !HasPackIcons()) return;

        auto klass = Il2cppUtils::get_class_from_instance(self);
        if (!klass) return;
        std::string className = klass->name;

        if (className == "Image") {
            static auto get_sprite = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Image", "get_sprite");
            if (!get_sprite) return;
            auto sprite = get_sprite->Invoke<void*>(self);
            if (!sprite) return;
            std::string name = GetObjectName(sprite);
            if (auto replacementSprite = GetOrCreateReplacementSprite(name, sprite, true)) {
                LogImageResourceDebug("Graphic.OnEnable.Image", self, name, true);
                LogSpriteReplacementDebug("Graphic.OnEnable.Image", self, name, sprite, replacementSprite);
                static auto set_sprite = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "Image", "set_sprite");
                applying_image_replacement = true;
                set_sprite->Invoke<void>(self, replacementSprite);
                applying_image_replacement = false;
                SetImagePreserveAspect(self);
                AdjustLoveChanceSlot(self, name);
            }
        } else if (className == "RawImage") {
            static auto get_texture = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "RawImage", "get_texture");
            if (!get_texture) return;
            auto texture = get_texture->Invoke<void*>(self);
            if (!texture) return;
            std::string name = GetObjectName(texture);
            if (auto replacementTexture = GetOrCreateReplacementTexture(name, true)) {
                LogImageResourceDebug("Graphic.OnEnable.RawImage", self, name, true);
                static auto set_texture = Il2cppUtils::GetMethod("UnityEngine.UI.dll", "UnityEngine.UI", "RawImage", "set_texture");
                applying_image_replacement = true;
                set_texture->Invoke<void>(self, replacementTexture);
                applying_image_replacement = false;
            }
        }
    }

    DEFINE_HOOK(void, Image_set_sprite, (void* self, void* value, void* method)) {
        if (applying_image_replacement) return Image_set_sprite_Orig(self, value, method);
        if (!Config::replaceImages && !HasPackIcons()) return Image_set_sprite_Orig(self, value, method);
        if (value) {
            std::string name = GetObjectName(value);
            if (!name.empty()) {
                LogImageResourceDebug("Image.set_sprite", self, name, false);
                if (auto replacementSprite = GetOrCreateReplacementSprite(name, value, false)) {
                    LogImageResourceDebug("Image.set_sprite", self, name, true);
                    LogSpriteReplacementDebug("Image.set_sprite", self, name, value, replacementSprite);
                    Image_set_sprite_Orig(self, replacementSprite, method);
                    SetImagePreserveAspect(self);
                    AdjustLoveChanceSlot(self, name);
                    return;
                }
            }
        }
        return Image_set_sprite_Orig(self, value, method);
    }

    DEFINE_HOOK(void, Image_set_overrideSprite, (void* self, void* value, void* method)) {
        if (applying_image_replacement) return Image_set_overrideSprite_Orig(self, value, method);
        if (!Config::replaceImages && !HasPackIcons()) return Image_set_overrideSprite_Orig(self, value, method);
        if (value) {
            std::string name = GetObjectName(value);
            if (!name.empty()) {
                LogImageResourceDebug("Image.set_overrideSprite", self, name, false);
                if (auto replacementSprite = GetOrCreateReplacementSprite(name, value, false)) {
                    LogImageResourceDebug("Image.set_overrideSprite", self, name, true);
                    LogSpriteReplacementDebug("Image.set_overrideSprite", self, name, value, replacementSprite);
                    Image_set_overrideSprite_Orig(self, replacementSprite, method);
                    SetImagePreserveAspect(self);
                    AdjustLoveChanceSlot(self, name);
                    return;
                }
            }
        }
        return Image_set_overrideSprite_Orig(self, value, method);
    }

    DEFINE_HOOK(void, RawImage_set_texture, (void* self, void* value, void* method)) {
        if (applying_image_replacement) return RawImage_set_texture_Orig(self, value, method);
        if (!Config::replaceImages && !HasPackIcons()) return RawImage_set_texture_Orig(self, value, method);
        if (value) {
            std::string name = GetObjectName(value);
            if (!name.empty()) {
                LogImageResourceDebug("RawImage.set_texture", self, name, false);
                if (auto replacementTexture = GetOrCreateReplacementTexture(name, false)) {
                    LogImageResourceDebug("RawImage.set_texture", self, name, true);
                    return RawImage_set_texture_Orig(self, replacementTexture, method);
                }
            }
        }
        return RawImage_set_texture_Orig(self, value, method);
    }


    DEFINE_HOOK(void*, AssetBundle_LoadAsset, (void* self, Il2cppString* name, void* method)) {
        auto ret = AssetBundle_LoadAsset_Orig(self, name, method);
        if (Config::debugImageResourceLog && name) {
            Log::DebugFmt("ResourceDebug[AssetBundle.LoadAsset]: asset=%s", name->ToString().c_str());
        }
        return ret;
    }


    DEFINE_HOOK(void, OctoResourceLoader_LoadFromCacheOrDownload,
                (void* self, Il2cppString* resourceName, void* onComplete, void* onProgress, void* method)) {

        if (!resourceName) {
            return OctoResourceLoader_LoadFromCacheOrDownload_Orig(self, resourceName, onComplete, onProgress, method);
        }

        const auto resourceNameStr = resourceName->ToString();
        HoshimiLocal::Log::DebugFmt("OctoResourceLoader_LoadFromCacheOrDownload: %s\n", resourceNameStr.c_str());

        std::string replaceStr;
        if (Local::GetResourceText(resourceNameStr, &replaceStr)) {
            const auto onComplete_klass = Il2cppUtils::get_class_from_instance(onComplete);
            const auto onComplete_invoke_mtd = UnityResolve::Invoke<Il2cppUtils::MethodInfo*>(
                    "il2cpp_class_get_method_from_name", onComplete_klass, "Invoke", 2);
            if (onComplete_invoke_mtd) {
                const auto onComplete_invoke = reinterpret_cast<void (*)(void*, Il2cppString*, void*)>(
                        onComplete_invoke_mtd->methodPointer
                );
                onComplete_invoke(onComplete, UnityResolve::UnityType::String::New(replaceStr), nullptr);
                return;
            }
        }

        return OctoResourceLoader_LoadFromCacheOrDownload_Orig(self, resourceName, onComplete, onProgress, method);
    }

    // Returns the part of a character model that packs can replace ("hair" or "body"), or an empty
    // string when the asset name (mdl_chr_<asset>_<part>) is something else.
    std::string_view GetReplaceableModelPart(std::string_view assetName) {
        constexpr std::string_view prefix = "mdl_chr_";
        if (!assetName.starts_with(prefix)) return {};
        for (const std::string_view suffix : {std::string_view("_hair"), std::string_view("_body")}) {
            if (assetName.size() > prefix.size() + suffix.size() && assetName.ends_with(suffix)) {
                return suffix.substr(1);
            }
        }
        return {};
    }

    using GetAllAssetNames_t = UnityResolve::UnityType::Array<Il2cppString*>* (*)(void*);
    GetAllAssetNames_t GetAllAssetNamesIcall() {
        static auto icall = reinterpret_cast<GetAllAssetNames_t>(
                Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::GetAllAssetNames()"));
        return icall;
    }

    using UnloadBundle_t = void (*)(void*, bool);
    UnloadBundle_t UnloadBundleIcall() {
        static auto icall = reinterpret_cast<UnloadBundle_t>(
                Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::Unload(System.Boolean)"));
        return icall;
    }

    // Reads the container path of the single asset in a replacement bundle from the
    // GetAllAssetNames result. Returns false and sets failure when there is not exactly one.
    bool ReadSingleAssetName(UnityResolve::UnityType::Array<Il2cppString*>* assetNames,
                             std::string* assetPath, std::string* failure) {
        if (!assetNames) {
            *failure = "GetAllAssetNames returned null";
            return false;
        }
        if (assetNames->max_length != 1) {
            *failure = "expected exactly one asset, found " + std::to_string(assetNames->max_length);
            return false;
        }
        const auto managedPath = assetNames->At(0);
        *assetPath = managedPath ? managedPath->ToString() : std::string();
        return true;
    }

    // Reads the container path of the single model in a replacement bundle. The model must be the
    // same part as the requested one.
    // Returns false and sets failure when the bundle must not be used.
    bool ReadModelAssetName(UnityResolve::UnityType::Array<Il2cppString*>* assetNames, std::string_view part,
                            std::string* assetPath, std::string* failure) {
        if (!ReadSingleAssetName(assetNames, assetPath, failure)) return false;

        // Check the file name only: the path may include folders and an extension.
        auto stem = assetPath->substr(assetPath->find_last_of('/') + 1);
        stem = stem.substr(0, stem.find_last_of('.'));
        if (GetReplaceableModelPart(stem) != part) {
            *failure = "asset is not a " + std::string(part) + " model: " + *assetPath;
            return false;
        }
        return true;
    }

    // Reads models/<bundlePath> into a managed byte array and loads it as an AssetBundle in
    // memory. On success *bundle holds the loaded bundle and *fileSize its length; on failure
    // *bundle is null and *failure explains why. Shared by the chibi and the model paths.
    void LoadReplacementBundleFile(const std::filesystem::path& bundlePath, void** bundle,
                                   size_t* fileSize, std::string* failure) {
        static auto byteKlass = Il2cppUtils::GetClass("mscorlib.dll", "System", "Byte");
        if (!byteKlass) {
            *failure = "System.Byte class not found";
            return;
        }
        using LoadFromMemoryInternal_t = void* (*)(void*, uint32_t);
        static auto LoadFromMemory_Internal = reinterpret_cast<LoadFromMemoryInternal_t>(
                Il2cppUtils::il2cpp_resolve_icall("UnityEngine.AssetBundle::LoadFromMemory_Internal(System.Byte[],System.UInt32)"));
        if (!LoadFromMemory_Internal) {
            *failure = "AssetBundle.LoadFromMemory_Internal icall not found";
            return;
        }

        void* il2cppBytes = nullptr;
        try {
            std::ifstream file(bundlePath, std::ios::binary);
            if (!file.is_open()) {
                *failure = "cannot open bundle at " + bundlePath.string();
            } else {
                file.seekg(0, std::ios::end);
                const auto tmpFileSize = file.tellg();
                if (tmpFileSize <= 0) {
                    *failure = "bundle is empty or unreadable at " + bundlePath.string();
                } else {
                    *fileSize = static_cast<size_t>(tmpFileSize);
                    file.seekg(0, std::ios::beg);

                    std::vector<uint8_t> bytes(*fileSize);
                    file.read(reinterpret_cast<char*>(bytes.data()), *fileSize);
                    if (!file.good()) {
                        *failure = "failed to read bundle at " + bundlePath.string();
                    } else {
                        auto il2cppBytesArray = UnityResolve::UnityType::Array<uint8_t>::New(byteKlass, bytes.size());
                        if (!il2cppBytesArray) {
                            *failure = "failed to allocate managed byte array";
                        } else {
                            std::memcpy(reinterpret_cast<void*>(il2cppBytesArray->GetData()), bytes.data(), bytes.size());
                            il2cppBytes = il2cppBytesArray;
                        }
                    }
                }
            }
        } catch (const std::exception& e) {
            *failure = std::string("exception: ") + e.what();
        } catch (...) {
            *failure = "unknown exception";
        }

        if (!il2cppBytes) {
            return;
        }

        *bundle = LoadFromMemory_Internal(il2cppBytes, 0);
        if (!*bundle) {
            *failure = "LoadFromMemory_Internal returned null";
        }
    }

    // One of the three bundles of a 2D chibi hair or chibi costume.
    struct ChibiBundleName {
        std::string chibi;      // spi_sd_chr_hair_<asset> or spi_sd_chr_cos_<asset>, shared by all three
        std::string_view part;  // "" (texture), ".atlas" or ".skl"
        bool isCostume;
    };
    constexpr std::string_view chibiParts[] = {"", ".atlas", ".skl"};

    // Splits the exact name of a chibi bundle: spi_sd_chr_hair_<asset> or spi_sd_chr_cos_<asset>,
    // with optional .atlas and .skl suffixes. <asset> consists of lower-case letters, digits and
    // hyphens. Returns nullopt when the name is not a chibi bundle.
    std::optional<ChibiBundleName> GetChibiBundleName(std::string_view name) {
        constexpr std::string_view hairPrefix = "spi_sd_chr_hair_";
        constexpr std::string_view costumePrefix = "spi_sd_chr_cos_";
        const bool isCostume = name.starts_with(costumePrefix);
        if (!isCostume && !name.starts_with(hairPrefix)) return std::nullopt;
        const auto part = name.ends_with(chibiParts[1]) ? chibiParts[1]
                : name.ends_with(chibiParts[2]) ? chibiParts[2] : chibiParts[0];
        const auto chibi = name.substr(0, name.size() - part.size());
        const auto prefixSize = isCostume ? costumePrefix.size() : hairPrefix.size();
        if (chibi.size() <= prefixSize) return std::nullopt;
        for (const char c : chibi.substr(prefixSize)) {
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-') return std::nullopt;
        }
        return ChibiBundleName{std::string(chibi), part, isCostume};
    }

    // Reads the container path of the single asset in a costume chibi bundle. The asset must be the
    // same part of a costume chibi as the requested one.
    // Returns false and sets failure when the bundle must not be used.
    bool ReadChibiAssetName(UnityResolve::UnityType::Array<Il2cppString*>* assetNames, std::string_view part,
                            std::string* assetPath, std::string* failure) {
        if (!ReadSingleAssetName(assetNames, assetPath, failure)) return false;

        // Check the file name only: the path may include folders and an extension.
        const auto fileName = assetPath->substr(assetPath->find_last_of('/') + 1);
        auto own = GetChibiBundleName(fileName);
        if (!own) own = GetChibiBundleName(std::string_view(fileName).substr(0, fileName.find_last_of('.')));
        if (!own || !own->isCostume || own->part != part) {
            *failure = "asset is not the same part of a costume chibi: " + *assetPath;
            return false;
        }
        return true;
    }

    // Loads the replacement of one chibi bundle; on failure *bundle is null and *failure explains
    // why. A costume chibi may be made for another outfit, so *assetPath returns the name of its
    // asset. It stays empty for a chibi hair, whose asset names already match the requested ones.
    void LoadChibiBundle(const std::string& chibi, std::string_view part, bool isCostume, void** bundle,
                         size_t* fileSize, std::string* assetPath, std::string* failure) {
        if (isCostume && (!GetAllAssetNamesIcall() || !UnloadBundleIcall())) {
            *failure = "AssetBundle.GetAllAssetNames or Unload icall not found";
            return;
        }
        // Read from models/ (not local-files/models) to avoid FilesChecker wiping.
        LoadReplacementBundleFile(Local::GetBasePath() / "models" / (chibi + std::string(part) + ".unity3d"),
                                  bundle, fileSize, failure);
        if (!*bundle || !isCostume) return;
        if (!ReadChibiAssetName(GetAllAssetNamesIcall()(*bundle), part, assetPath, failure)) {
            UnloadBundleIcall()(*bundle, true);
            *bundle = nullptr;
        }
    }

    // Decides once per chibi whether all three bundles can be replaced together: only when all
    // three files exist. The files of a costume chibi are also opened once, because its parts have
    // other names than the official ones and cannot work together with them. The decision is kept
    // for the rest of the process, so official and replaced parts are never mixed when files appear
    // later. A disabled chibi never logs again.
    namespace ChibiReplace {
        enum class Decision { Checking, Off, On };
        std::mutex mutex{};
        std::unordered_map<std::string, Decision> decisions{};

        bool CanOpenAll(const std::string& chibi) {
            for (const auto part : chibiParts) {
                void* bundle = nullptr;
                size_t fileSize = 0;
                std::string assetPath, failure;
                LoadChibiBundle(chibi, part, true, &bundle, &fileSize, &assetPath, &failure);
                if (!bundle) {
                    Log::ErrorFmt("[ModelReplace] %s%s: %s, using original for all three chibi files",
                                  chibi.c_str(), part.data(), failure.c_str());
                    return false;
                }
                UnloadBundleIcall()(bundle, true);
            }
            return true;
        }

        bool IsEnabled(const ChibiBundleName& name) {
            std::unique_lock lock(mutex);
            const auto iter = decisions.find(name.chibi);
            if (iter != decisions.end()) {
                // Requested again while its files are being opened below: they cannot be used for
                // this request, so the original is used for all three.
                if (iter->second == Decision::Checking) iter->second = Decision::Off;
                return iter->second == Decision::On;
            }
            const bool exist = std::all_of(std::begin(chibiParts), std::end(chibiParts),
                    [&](std::string_view part) {
                        std::error_code error;
                        return std::filesystem::is_regular_file(Local::GetBasePath() / "models" /
                                (name.chibi + std::string(part) + ".unity3d"), error);
                    });
            if (!exist || !name.isCostume) {
                decisions.emplace(name.chibi, exist ? Decision::On : Decision::Off);
                return exist;
            }

            // Unity may run callbacks that request another chibi, so open the files without the lock.
            decisions.emplace(name.chibi, Decision::Checking);
            lock.unlock();
            const bool canOpenAll = CanOpenAll(name.chibi);
            lock.lock();
            // Keep a decision made in the meantime.
            auto& decision = decisions.at(name.chibi);
            if (decision == Decision::Checking) decision = canOpenAll ? Decision::On : Decision::Off;
            return decision == Decision::On;
        }

        void SetDisabled(const ChibiBundleName& name) {
            std::lock_guard lock(mutex);
            decisions.insert_or_assign(name.chibi, Decision::Off);
        }
    }

    DEFINE_HOOK(void, OctoAssetBundleLoader_LoadFromCacheOrDownload,
                (void* self, Il2cppString* assetBundleName, void* onComplete, void* onProgress, void* method)) {

        // Accept a name that already ends in .unity3d; reject path separators and "..".
        std::string name = assetBundleName ? assetBundleName->ToString() : std::string();
        if (name.empty()) {
            return OctoAssetBundleLoader_LoadFromCacheOrDownload_Orig(self, assetBundleName, onComplete, onProgress, method);
        }
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
            name.find("..") != std::string::npos) {
            return OctoAssetBundleLoader_LoadFromCacheOrDownload_Orig(self, assetBundleName, onComplete, onProgress, method);
        }
        if (Config::debugImageResourceLog &&
            (name.find("spi_sd_chr_hair_") != std::string::npos || name.find("spi_sd_chr_cos_") != std::string::npos)) {
            Log::DebugFmt("[ModelReplace] chibi bundle requested: %s", name.c_str());
        }
        if (name.size() >= 8 && name.compare(name.size() - 8, 8, ".unity3d") == 0) {
            // keep as-is
        } else {
            name += ".unity3d";
        }

        // The game asks the bundle for an asset with the bundle's own name, without the extension.
        const auto requestedAsset = name.substr(0, name.size() - 8);

        // An official bundle must be asked for its own name, so forget any replacement name first.
        const auto useOriginal = [&]() {
            ModelReplaceNames::Remove(requestedAsset);
            OctoAssetBundleLoader_LoadFromCacheOrDownload_Orig(self, assetBundleName, onComplete, onProgress, method);
        };

        // A 2D chibi hair or costume consists of three bundles that must be replaced together. The
        // asset names of a chibi hair already match the requested name. A costume chibi may be made
        // for another outfit, so its asset names are mapped like those of the models. The loaded
        // assets are never renamed: Spine matches the texture's name to the page name in the atlas.
        // The requested name is logged above, before every early return, so a phone log shows the
        // exact requested name in every case.
        // A request without the .unity3d ending is handled exactly like one with it; the ending is
        // appended to `name` above, so `requestedAsset` is the same in both cases.
        if (const auto chibiName = GetChibiBundleName(requestedAsset); chibiName) {
            if (!ChibiReplace::IsEnabled(*chibiName)) return useOriginal();
            if (!onComplete) {
                Log::ErrorFmt("[ModelReplace] %s: onComplete is null, using original", name.c_str());
                return useOriginal();
            }
            const auto onComplete_klass = Il2cppUtils::get_class_from_instance(onComplete);
            if (!onComplete_klass) {
                Log::ErrorFmt("[ModelReplace] %s: onComplete class not found, using original", name.c_str());
                return useOriginal();
            }
            const auto onComplete_invoke_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    onComplete_klass, "Invoke", 2);
            if (!onComplete_invoke_mtd || !onComplete_invoke_mtd->methodPointer) {
                Log::ErrorFmt("[ModelReplace] %s: onComplete.Invoke(2) not found or has no method pointer, using original", name.c_str());
                return useOriginal();
            }
            size_t fileSize = 0;
            std::string assetPath, failure;
            void* bundle = nullptr;
            LoadChibiBundle(chibiName->chibi, chibiName->part, chibiName->isCostume, &bundle, &fileSize, &assetPath, &failure);
            if (!bundle) {
                // One failure means the other two would mix with the official part, so stop replacing.
                Log::ErrorFmt("[ModelReplace] %s: %s, using original", name.c_str(), failure.c_str());
                ChibiReplace::SetDisabled(*chibiName);
                return useOriginal();
            }

            // Set before onComplete: the game may ask for the asset from inside the callback.
            if (chibiName->isCostume) ModelReplaceNames::Set(requestedAsset, assetPath);

            // Invoke onComplete with the bundle, null (LoadError) and the trailing MethodInfo.
            const auto onComplete_invoke = reinterpret_cast<void (*)(void*, void*, void*, void*)>(
                    onComplete_invoke_mtd->methodPointer
            );
            onComplete_invoke(onComplete, bundle, nullptr, onComplete_invoke_mtd);
            Log::InfoFmt("[ModelReplace] %s replaced (%zu bytes)", name.c_str(), fileSize);
            return;
        }

        // Only hook mdl_chr_*_hair and mdl_chr_*_body models.
        const auto modelPart = GetReplaceableModelPart(requestedAsset);
        if (modelPart.empty()) {
            return OctoAssetBundleLoader_LoadFromCacheOrDownload_Orig(self, assetBundleName, onComplete, onProgress, method);
        }

        // A body whose rename failed earlier in this process cannot use the replacement: load the
        // original before any replacement file is read.
        if (modelPart == "body" && ModelReplaceNames::IsRenameFailed(requestedAsset)) {
            Log::InfoFmt("[ModelReplace] %s: rename failed before, loading the original", name.c_str());
            ModelReplaceNames::Remove(requestedAsset);
            return OctoAssetBundleLoader_LoadFromCacheOrDownload_Orig(self, assetBundleName, onComplete, onProgress, method);
        }

        // Read from models/ (not local-files/models) to avoid FilesChecker wiping.
        const auto bundlePath = Local::GetBasePath() / "models" / name;
        if (std::error_code error; !std::filesystem::is_regular_file(bundlePath, error)) {
            if (Config::debugImageResourceLog) {
                Log::DebugFmt("[ModelReplace] %s: no replacement at %s", name.c_str(), bundlePath.c_str());
            }
            return useOriginal();
        }

        // Resolve and validate everything needed before loading so a loaded bundle is never leaked.
        if (!onComplete) {
            Log::ErrorFmt("[ModelReplace] %s: onComplete is null, using original", name.c_str());
            return useOriginal();
        }
        const auto onComplete_klass = Il2cppUtils::get_class_from_instance(onComplete);
        if (!onComplete_klass) {
            Log::ErrorFmt("[ModelReplace] %s: onComplete class not found, using original", name.c_str());
            return useOriginal();
        }
        const auto onComplete_invoke_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                onComplete_klass, "Invoke", 2);
        if (!onComplete_invoke_mtd || !onComplete_invoke_mtd->methodPointer) {
            Log::ErrorFmt("[ModelReplace] %s: onComplete.Invoke(2) not found or has no method pointer, using original", name.c_str());
            return useOriginal();
        }

        const auto GetAllAssetNames = GetAllAssetNamesIcall();
        const auto Unload = UnloadBundleIcall();
        if (!GetAllAssetNames || !Unload) {
            Log::ErrorFmt("[ModelReplace] %s: AssetBundle.GetAllAssetNames or Unload icall not found, using original", name.c_str());
            return useOriginal();
        }

        // Load the replacement bundle with the same shared function the chibi path uses.
        void* bundle = nullptr;
        size_t fileSize = 0;
        std::string failure;
        LoadReplacementBundleFile(bundlePath, &bundle, &fileSize, &failure);
        if (!bundle) {
            Log::ErrorFmt("[ModelReplace] %s: %s, using original", name.c_str(), failure.c_str());
            return useOriginal();
        }

        // The file may be built for another hair or outfit, so its asset can have a different name.
        std::string assetPath;
        if (!ReadModelAssetName(GetAllAssetNames(bundle), modelPart, &assetPath, &failure)) {
            Unload(bundle, true);
            Log::ErrorFmt("[ModelReplace] %s: %s, using original", name.c_str(), failure.c_str());
            return useOriginal();
        }
        // A body whose own name differs from the requested name is renamed once it is loaded
        // (see AssetBundleRequest_GetResult); one that already matches needs neither rename nor
        // the set_name method.
        if (modelPart == "body" && GetAssetStem(assetPath) != requestedAsset && !GetObjectSetNameMethod()) {
            Unload(bundle, true);
            Log::ErrorFmt("[ModelReplace] %s: Object.set_name not found, using original", name.c_str());
            return useOriginal();
        }
        // Set before onComplete: the game may ask for the asset from inside the callback.
        ModelReplaceNames::Set(requestedAsset, assetPath);

        // Invoke onComplete with the bundle, null (LoadError) and the trailing MethodInfo.
        const auto onComplete_invoke = reinterpret_cast<void (*)(void*, void*, void*, void*)>(
                onComplete_invoke_mtd->methodPointer
        );
        onComplete_invoke(onComplete, bundle, nullptr, onComplete_invoke_mtd);
        Log::InfoFmt("[ModelReplace] %s replaced (%zu bytes)", name.c_str(), fileSize);
    }

    DEFINE_HOOK(void, OnDownloadProgress_Invoke, (void* self, Il2cppString* name, uint64_t receivedLength, uint64_t contentLength)) {
        if (name) {
            Log::DebugFmt("OnDownloadProgress_Invoke: %s, %lu/%lu", name->ToString().c_str(), receivedLength, contentLength);
        }
        OnDownloadProgress_Invoke_Orig(self, name, receivedLength, contentLength);
    }

    // UnHooked
    DEFINE_HOOK(UnityResolve::UnityType::String*, UI_I18n_GetOrDefault, (void* self,
            UnityResolve::UnityType::String* key, UnityResolve::UnityType::String* defaultKey, void* method)) {

        auto ret = UI_I18n_GetOrDefault_Orig(self, key, defaultKey, method);

        // Log::DebugFmt("UI_I18n_GetOrDefault: key: %s, default: %s, result: %s", key->ToString().c_str(), defaultKey->ToString().c_str(), ret->ToString().c_str());

        return ret;
        // return UnityResolve::UnityType::String::New("[I18]" + ret->ToString());
    }

    enum class SolisMasterIdType {
        CostumeId,
        HairId,
        PhotoPoseId,
        MusicId
    };

    std::vector<std::string> GetSolisMasterIdAll(SolisMasterIdType getType = SolisMasterIdType::CostumeId,
                                                 const std::string& characterId = "") {
        std::vector<std::string> ret{};

        const char* masterGetterName = getType == SolisMasterIdType::CostumeId ? "get_CostumeMaster" :
                                       getType == SolisMasterIdType::HairId ? "get_HairMaster" :
                                       getType == SolisMasterIdType::PhotoPoseId ? "get_PhotoPoseMaster" : "get_MusicMaster";
        const char* masterClassName = getType == SolisMasterIdType::CostumeId ? "CostumeMaster" :
                                      getType == SolisMasterIdType::HairId ? "HairMaster" :
                                      getType == SolisMasterIdType::PhotoPoseId ? "PhotoPoseMaster" : "MusicMaster";
        const char* protoClassName = getType == SolisMasterIdType::CostumeId ? "Costume" :
                                     getType == SolisMasterIdType::HairId ? "Hair" :
                                     getType == SolisMasterIdType::PhotoPoseId ? "PhotoPose" : "Music";

        static auto get_CostumeMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                               "MasterManager", "get_CostumeMaster");
        static auto get_MusicMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                             "MasterManager", "get_MusicMaster");
        static auto get_HairMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                            "MasterManager", "get_HairMaster");
        static auto get_PhotoPoseMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                 "MasterManager", "get_PhotoPoseMaster");
        static auto CostumeMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                               "CostumeMaster", "GetAllWithSortByKey",
                                                                               {"Solis.Common.Master.CostumeSortType"});
        static auto MusicMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                             "MusicMaster", "GetAllWithSortByKey",
                                                                             {"Solis.Common.Master.MusicSortType"});
        static auto HairMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                            "HairMaster", "GetAllWithSortByKey",
                                                                            {"Solis.Common.Master.HairSortType"});
        static auto PhotoPoseMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                                 "PhotoPoseMaster", "GetAllWithSortByKey",
                                                                                 {"Solis.Common.Master.PhotoPoseSortType"});
        static auto Costume_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                            "Costume", "get_Id");
        static auto Costume_get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                     "Costume", "get_CharacterId");
        static auto Music_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                          "Music", "get_Id");
        static auto Music_get_Is3DAvailable = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                     "Music", "get_Is3DAvailable");
        static auto Hair_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                         "Hair", "get_Id");
        static auto Hair_get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                  "Hair", "get_CharacterId");
        static auto PhotoPose_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                              "PhotoPose", "get_Id");

        auto getMaster = getType == SolisMasterIdType::CostumeId ? get_CostumeMaster :
                         getType == SolisMasterIdType::HairId ? get_HairMaster :
                         getType == SolisMasterIdType::PhotoPoseId ? get_PhotoPoseMaster : get_MusicMaster;
        auto getAllWithSortByKey = getType == SolisMasterIdType::CostumeId ? CostumeMaster_GetAllWithSortByKey :
                                   getType == SolisMasterIdType::HairId ? HairMaster_GetAllWithSortByKey :
                                   getType == SolisMasterIdType::PhotoPoseId ? PhotoPoseMaster_GetAllWithSortByKey : MusicMaster_GetAllWithSortByKey;
        auto getId = getType == SolisMasterIdType::CostumeId ? Costume_get_Id :
                     getType == SolisMasterIdType::HairId ? Hair_get_Id :
                     getType == SolisMasterIdType::PhotoPoseId ? PhotoPose_get_Id : Music_get_Id;
        if (!getMaster || !getAllWithSortByKey || !getId) {
            Log::ErrorFmt("GetSolisMasterIdAll failed: %s/%s/%s missing", masterGetterName, masterClassName, protoClassName);
            return ret;
        }

        auto master = getMaster->Invoke<void*>(nullptr);
        if (!master) {
            Log::ErrorFmt("%s failed: %p", masterGetterName, master);
            return ret;
        }

        auto masterList = getAllWithSortByKey->Invoke<void*>(master, 0x0);
        if (!masterList) {
            Log::ErrorFmt("%s.GetAllWithSortByKey failed: %p", masterClassName, masterList);
            return ret;
        }

        Il2cppUtils::Tools::CSListEditor<void*> listEditor(masterList);
        for (auto item : listEditor) {
            if (!item) continue;

            if (getType == SolisMasterIdType::CostumeId) {
                if (!characterId.empty() && Costume_get_CharacterId) {
                    auto itemCharacterId = Costume_get_CharacterId->Invoke<Il2cppString*>(item);
                    if (!itemCharacterId || itemCharacterId->ToString() != characterId) continue;
                }
            }
            else if (getType == SolisMasterIdType::HairId) {
                if (!characterId.empty() && Hair_get_CharacterId) {
                    auto itemCharacterId = Hair_get_CharacterId->Invoke<Il2cppString*>(item);
                    if (!itemCharacterId || itemCharacterId->ToString() != characterId) continue;
                }
            }
            else if (getType == SolisMasterIdType::MusicId) {
                if (Music_get_Is3DAvailable && !Music_get_Is3DAvailable->Invoke<bool>(item)) continue;
            }

            auto id = getId->Invoke<Il2cppString*>(item);
            if (!id) continue;
            auto idStr = id->ToString();
            if (!idStr.empty() && std::find(ret.begin(), ret.end(), idStr) == ret.end()) {
                ret.emplace_back(idStr);
            }
        }

        return ret;
    }

    bool IsSolisMasterIdExists(const std::string& id, SolisMasterIdType getType) {
        if (id.empty()) return false;
        static std::unordered_set<std::string> costumeIds{};
        static std::unordered_set<std::string> hairIds{};
        static std::unordered_set<std::string> photoPoseIds{};
        static std::unordered_set<std::string> musicIds{};

        auto& ids = getType == SolisMasterIdType::CostumeId ? costumeIds :
                    getType == SolisMasterIdType::HairId ? hairIds :
                    getType == SolisMasterIdType::PhotoPoseId ? photoPoseIds : musicIds;
        if (ids.empty()) {
            auto allIds = GetSolisMasterIdAll(getType);
            ids.insert(allIds.begin(), allIds.end());
        }
        return ids.contains(id);
    }

    void* AddSolisIdsToUserDataCollectionFromMaster(void* origList, std::vector<std::string>& allIds,
                                                    const char* userClassName, UnityResolve::Method* get_Id,
                                                    UnityResolve::Method* set_Id, UnityResolve::Method* Clone) {
        if (!origList) return origList;

        std::unordered_set<std::string> existIds{};
        Il2cppUtils::Tools::CSListEditor listEditor(origList);
        auto origCount = listEditor.get_Count();

        for (auto i : listEditor) {
            auto id = get_Id->Invoke<Il2cppString*>(i);
            if (!id) continue;
            existIds.emplace(id->ToString());
        }

        static auto UserCostume_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                              "UserCostume");
        static auto UserHair_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                           "UserHair");
        static auto UserPhotoPose_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                "UserPhotoPose");
        static auto UserMusic_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                            "UserMusic");
        static auto UserCostume_ctor = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                              "UserCostume", ".ctor");
        static auto UserHair_ctor = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                           "UserHair", ".ctor");
        static auto UserPhotoPose_ctor = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                "UserPhotoPose", ".ctor");
        static auto UserMusic_ctor = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                            "UserMusic", ".ctor");

        auto className = std::string(userClassName);
        auto klass = className == "UserCostume" ? UserCostume_klass :
                     className == "UserHair" ? UserHair_klass :
                     className == "UserPhotoPose" ? UserPhotoPose_klass : UserMusic_klass;
        auto ctor = className == "UserCostume" ? UserCostume_ctor :
                    className == "UserHair" ? UserHair_ctor :
                    className == "UserPhotoPose" ? UserPhotoPose_ctor : UserMusic_ctor;

        for (auto& i : allIds) {
            if (i.empty()) continue;
            if (existIds.contains(i)) continue;

            void* userData = nullptr;
            if (origCount > 0 && Clone) {
                userData = Clone->Invoke<void*>(listEditor.get_Item(0));
            }
            else if (klass && ctor) {
                userData = klass->New<void*>();
                ctor->Invoke<void>(userData);
            }
            if (!userData) continue;

            set_Id->Invoke<void>(userData, Il2cppString::New(i));
            listEditor.Add(userData);
            existIds.emplace(i);
        }
        return origList;
    }

    void* AddSolisCostumesToUserCollection(void* origList, const std::string& characterId = "") {
        if (!origList) return origList;

        static auto UserCostume_Clone = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                               "UserCostume", "Clone");
        static auto UserCostume_get_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                       "UserCostume", "get_CostumeId");
        static auto UserCostume_set_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                       "UserCostume", "set_CostumeId");
        if (!UserCostume_Clone || !UserCostume_get_CostumeId || !UserCostume_set_CostumeId) {
            Log::Error("AddSolisCostumesToUserCollection failed: UserCostume methods missing");
            return origList;
        }

        auto allIds = GetSolisMasterIdAll(SolisMasterIdType::CostumeId, characterId);
        return AddSolisIdsToUserDataCollectionFromMaster(origList, allIds, "UserCostume",
                                                         UserCostume_get_CostumeId, UserCostume_set_CostumeId,
                                                         UserCostume_Clone);
    }

    void* AddSolisHairsToUserCollection(void* origList, const std::string& characterId = "") {
        if (!origList) return origList;

        static auto UserHair_Clone = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                            "UserHair", "Clone");
        static auto UserHair_get_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                 "UserHair", "get_HairId");
        static auto UserHair_set_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                 "UserHair", "set_HairId");
        if (!UserHair_Clone || !UserHair_get_HairId || !UserHair_set_HairId) {
            Log::Error("AddSolisHairsToUserCollection failed: UserHair methods missing");
            return origList;
        }

        auto allIds = GetSolisMasterIdAll(SolisMasterIdType::HairId, characterId);
        return AddSolisIdsToUserDataCollectionFromMaster(origList, allIds, "UserHair",
                                                         UserHair_get_HairId, UserHair_set_HairId,
                                                         UserHair_Clone);
    }

    void* AddSolisMusicsToUserCollection(void* origList) {
        if (!origList) return origList;

        static auto UserMusic_Clone = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                            "UserMusic", "Clone");
        static auto UserMusic_get_MusicId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                   "UserMusic", "get_MusicId");
        static auto UserMusic_set_MusicId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                   "UserMusic", "set_MusicId");
        if (!UserMusic_Clone || !UserMusic_get_MusicId || !UserMusic_set_MusicId) {
            Log::Error("AddSolisMusicsToUserCollection failed: UserMusic methods missing");
            return origList;
        }

        auto allIds = GetSolisMasterIdAll(SolisMasterIdType::MusicId);
        return AddSolisIdsToUserDataCollectionFromMaster(origList, allIds, "UserMusic",
                                                         UserMusic_get_MusicId, UserMusic_set_MusicId,
                                                         UserMusic_Clone);
    }

    void* AddSolisPhotoPosesToUserCollection(void* origList) {
        if (!origList) return origList;

        static auto UserPhotoPose_Clone = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                 "UserPhotoPose", "Clone");
        static auto UserPhotoPose_get_PhotoPoseId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                           "UserPhotoPose", "get_PhotoPoseId");
        static auto UserPhotoPose_set_PhotoPoseId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Transaction",
                                                                           "UserPhotoPose", "set_PhotoPoseId");
        if (!UserPhotoPose_Clone || !UserPhotoPose_get_PhotoPoseId || !UserPhotoPose_set_PhotoPoseId) {
            Log::Error("AddSolisPhotoPosesToUserCollection failed: UserPhotoPose methods missing");
            return origList;
        }

        auto allIds = GetSolisMasterIdAll(SolisMasterIdType::PhotoPoseId);
        return AddSolisIdsToUserDataCollectionFromMaster(origList, allIds, "UserPhotoPose",
                                                         UserPhotoPose_get_PhotoPoseId, UserPhotoPose_set_PhotoPoseId,
                                                         UserPhotoPose_Clone);
    }

    void* NewSolisStringList(const std::vector<std::string>& ids) {
        static auto List_String_klass = Il2cppUtils::get_system_class_from_reflection_type_str(
            "System.Collections.Generic.List`1[System.String]");
        static auto List_String_ctor_mtd = List_String_klass ?
                Il2cppUtils::il2cpp_class_get_method_from_name(List_String_klass, ".ctor", 0) : nullptr;
        static auto List_String_ctor = List_String_ctor_mtd ?
                reinterpret_cast<void (*)(void*, void*)>(List_String_ctor_mtd->methodPointer) : nullptr;
        if (!List_String_klass || !List_String_ctor) return nullptr;

        auto list = UnityResolve::Invoke<void*>("il2cpp_object_new", List_String_klass);
        List_String_ctor(list, List_String_ctor_mtd);
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(list);
        for (const auto& id : ids) {
            if (!id.empty()) editor.Add(Il2cppString::New(id));
        }
        return list;
    }

    bool GetSolisDefaultLiveIdVectors(void* characterIds, std::vector<std::string>& costumeIds,
                                      std::vector<std::string>& hairIds) {
        if (!characterIds) return false;
        static auto get_CharacterMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                 "MasterManager", "get_CharacterMaster");
        static auto get_CostumeMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                               "MasterManager", "get_CostumeMaster");
        static auto CharacterMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                 "Solis.Common.Master",
                                                                                 "CharacterMaster", "GetAllWithSortByKey",
                                                                                 {"Solis.Common.Master.CharacterSortType"});
        static auto CostumeMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                               "Solis.Common.Master",
                                                                               "CostumeMaster", "GetAllWithSortByKey",
                                                                               {"Solis.Common.Master.CostumeSortType"});
        static auto Character_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                              "Character", "get_Id");
        static auto Costume_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                            "Costume", "get_Id");
        static auto Character_get_DefaultLiveCostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                "Solis.Common.Proto.Master",
                                                                                "Character", "get_DefaultLiveCostumeId");
        static auto Costume_get_DefaultHairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                       "Solis.Common.Proto.Master",
                                                                       "Costume", "get_DefaultHairId");
        if (!get_CharacterMaster || !get_CostumeMaster || !CharacterMaster_GetAllWithSortByKey ||
            !CostumeMaster_GetAllWithSortByKey || !Character_get_Id || !Costume_get_Id ||
            !Character_get_DefaultLiveCostumeId || !Costume_get_DefaultHairId) {
            Log::Error("GetSolisDefaultLiveIdVectors failed: master methods missing");
            return false;
        }

        auto characterMaster = get_CharacterMaster->Invoke<void*>(nullptr);
        auto costumeMaster = get_CostumeMaster->Invoke<void*>(nullptr);
        if (!characterMaster || !costumeMaster) return false;

        static std::unordered_map<std::string, std::string> defaultLiveCostumeByCharacter{};
        static std::unordered_map<std::string, std::string> defaultHairByCostume{};
        if (defaultLiveCostumeByCharacter.empty()) {
            auto characterList = CharacterMaster_GetAllWithSortByKey->Invoke<void*>(characterMaster, 0x0);
            if (!characterList) return false;

            Il2cppUtils::Tools::CSListEditor<void*> characterListEditor(characterList);
            for (auto character : characterListEditor) {
                if (!character) continue;
                auto characterId = Character_get_Id->Invoke<Il2cppString*>(character);
                auto costumeId = Character_get_DefaultLiveCostumeId->Invoke<Il2cppString*>(character);
                if (!characterId || !costumeId) continue;

                auto characterIdStr = characterId->ToString();
                auto costumeIdStr = costumeId->ToString();
                if (!characterIdStr.empty() && !costumeIdStr.empty()) {
                    defaultLiveCostumeByCharacter[characterIdStr] = costumeIdStr;
                }
            }
        }
        if (defaultHairByCostume.empty()) {
            auto costumeList = CostumeMaster_GetAllWithSortByKey->Invoke<void*>(costumeMaster, 0x0);
            if (!costumeList) return false;

            Il2cppUtils::Tools::CSListEditor<void*> costumeListEditor(costumeList);
            for (auto costume : costumeListEditor) {
                if (!costume) continue;
                auto costumeId = Costume_get_Id->Invoke<Il2cppString*>(costume);
                auto hairId = Costume_get_DefaultHairId->Invoke<Il2cppString*>(costume);
                if (!costumeId || !hairId) continue;

                auto costumeIdStr = costumeId->ToString();
                auto hairIdStr = hairId->ToString();
                if (!costumeIdStr.empty() && !hairIdStr.empty()) {
                    defaultHairByCostume[costumeIdStr] = hairIdStr;
                }
            }
        }
        if (defaultLiveCostumeByCharacter.empty() || defaultHairByCostume.empty()) return false;

        costumeIds.clear();
        hairIds.clear();
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> characterIdEditor(characterIds);
        for (auto characterId : characterIdEditor) {
            if (!characterId) return false;

            auto characterIdStr = characterId->ToString();
            auto costumeIt = defaultLiveCostumeByCharacter.find(characterIdStr);
            if (costumeIt == defaultLiveCostumeByCharacter.end()) return false;

            auto hairIt = defaultHairByCostume.find(costumeIt->second);
            if (hairIt == defaultHairByCostume.end()) return false;

            costumeIds.emplace_back(costumeIt->second);
            hairIds.emplace_back(hairIt->second);
        }

        if (costumeIds.empty() || costumeIds.size() != hairIds.size()) return false;
        return true;
    }

    bool TryGetSolisDefaultLiveIds(void* characterIds, void** safeCostumeIds, void** safeHairIds) {
        if (!characterIds || !safeCostumeIds || !safeHairIds) return false;

        std::vector<std::string> costumeIds{};
        std::vector<std::string> hairIds{};
        if (!GetSolisDefaultLiveIdVectors(characterIds, costumeIds, hairIds)) return false;

        auto newCostumeIds = NewSolisStringList(costumeIds);
        auto newHairIds = NewSolisStringList(hairIds);
        if (!newCostumeIds || !newHairIds) return false;

        *safeCostumeIds = newCostumeIds;
        *safeHairIds = newHairIds;
        Log::DebugFmt("TryGetSolisDefaultLiveIds replaced %d costume/hair ids", static_cast<int>(costumeIds.size()));
        return true;
    }

    bool ReplaceSolisRepeatedStringField(void* field, const std::vector<std::string>& ids) {
        if (!field || ids.empty()) return false;

        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(field);
        auto count = editor.get_Count();
        if (count == static_cast<int>(ids.size())) {
            for (int i = 0; i < count; ++i) {
                editor.set_Item(i, Il2cppString::New(ids[i]));
            }
            return true;
        }
        if (count == 0) {
            for (const auto& id : ids) {
                editor.Add(Il2cppString::New(id));
            }
            return editor.get_Count() == static_cast<int>(ids.size());
        }

        Log::DebugFmt("ReplaceSolisRepeatedStringField skipped: field count %d, replacement count %d",
                      count, static_cast<int>(ids.size()));
        return false;
    }

    bool ForceReplaceSolisRepeatedStringField(void* field, const std::vector<std::string>& ids) {
        if (!field || ids.empty()) return false;

        auto fieldKlass = Il2cppUtils::get_class_from_instance(field);
        auto clearMtd = fieldKlass ? Il2cppUtils::il2cpp_class_get_method_from_name(fieldKlass, "Clear", 0) : nullptr;
        if (!clearMtd) {
            Log::Error("ForceReplaceSolisRepeatedStringField failed: Clear missing");
            return false;
        }

        auto clear = reinterpret_cast<void (*)(void*, void*)>(clearMtd->methodPointer);
        clear(field, clearMtd);

        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(field);
        for (const auto& id : ids) {
            if (!id.empty()) editor.Add(Il2cppString::New(id));
        }
        return editor.get_Count() == static_cast<int>(ids.size());
    }

    std::string SolisRepeatedStringFieldToLogString(void* field) {
        if (!field) return "";

        std::string ret{};
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(field);
        auto count = editor.get_Count();
        for (int i = 0; i < count; ++i) {
            auto item = editor.get_Item(i);
            if (!item) continue;
            if (!ret.empty()) ret += ",";
            ret += item->ToString();
        }
        return ret;
    }

    std::string GetSolisApiSafeShootingCharacterId(const std::string& characterId) {
        if (characterId == "char-mna" || characterId == "char-mng") {
            return "char-ktn";
        }
        return characterId;
    }

    bool ReplaceSolisApiUnsafeShootingCharacterIds(void* characterIds) {
        if (!characterIds) return false;

        bool replaced = false;
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(characterIds);
        auto count = editor.get_Count();
        for (int i = 0; i < count; ++i) {
            auto characterId = editor.get_Item(i);
            if (!characterId) continue;

            auto oldId = characterId->ToString();
            auto safeId = GetSolisApiSafeShootingCharacterId(oldId);
            if (oldId == safeId) continue;

            editor.set_Item(i, Il2cppString::New(safeId));
            replaced = true;
            Log::DebugFmt("ReplaceSolisApiUnsafeShootingCharacterIds: %s -> %s",
                          oldId.c_str(), safeId.c_str());
        }
        return replaced;
    }

    bool ReplaceSolisApiUnsafeShootingCharacterId(void* request, UnityResolve::Method* get_CharacterId,
                                                  UnityResolve::Method* set_CharacterId) {
        if (!request || !get_CharacterId || !set_CharacterId) return false;

        auto characterId = get_CharacterId->Invoke<Il2cppString*>(request);
        if (!characterId) return false;

        auto oldId = characterId->ToString();
        auto safeId = GetSolisApiSafeShootingCharacterId(oldId);
        if (oldId == safeId) return false;

        set_CharacterId->Invoke<void>(request, Il2cppString::New(safeId));
        Log::DebugFmt("ReplaceSolisApiUnsafeShootingCharacterId: %s -> %s",
                      oldId.c_str(), safeId.c_str());
        return true;
    }

    bool ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(void* createShootingParams) {
        if (!createShootingParams) return false;

        static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateShootingParam", "get_MainCharacterId");
        static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateShootingParam", "set_MainCharacterId");
        if (!get_MainCharacterId || !set_MainCharacterId) return false;

        bool replaced = false;
        Il2cppUtils::Tools::CSListEditor<void*> editor(createShootingParams);
        auto count = editor.get_Count();
        for (int i = 0; i < count; ++i) {
            auto param = editor.get_Item(i);
            if (!param) continue;
            replaced |= ReplaceSolisApiUnsafeShootingCharacterId(param, get_MainCharacterId, set_MainCharacterId);
        }
        return replaced;
    }

    bool ReplaceSolisCheckShootingRequestIds(void* characterIds, void* costumeIds, void* hairIds) {
        std::vector<std::string> safeCostumeIds{};
        std::vector<std::string> safeHairIds{};
        if (!GetSolisDefaultLiveIdVectors(characterIds, safeCostumeIds, safeHairIds)) return false;

        Il2cppUtils::Tools::CSListEditor<Il2cppString*> characterEditor(characterIds);
        if (characterEditor.get_Count() <= 0 || !characterEditor.get_Item(0) ||
            safeCostumeIds.empty() || safeHairIds.empty()) {
            return false;
        }

        std::vector<std::string> safeCharacterIds{characterEditor.get_Item(0)->ToString()};
        std::vector<std::string> oneSafeCostumeId{safeCostumeIds[0]};
        std::vector<std::string> oneSafeHairId{safeHairIds[0]};
        auto replacedCharacter = ForceReplaceSolisRepeatedStringField(characterIds, safeCharacterIds);
        auto replacedCostume = ForceReplaceSolisRepeatedStringField(costumeIds, oneSafeCostumeId);
        auto replacedHair = ForceReplaceSolisRepeatedStringField(hairIds, oneSafeHairId);
        Log::DebugFmt("ReplaceSolisCheckShootingRequestIds result: character=%d costume=%d hair=%d count=%d",
                      replacedCharacter, replacedCostume, replacedHair, static_cast<int>(oneSafeCostumeId.size()));
        return replacedCharacter && replacedCostume && replacedHair;
    }

    bool ReplaceSolisPhotoCheckConditionIds(void* request) {
        if (!request) return false;

        static auto get_ActionType = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "PhotoCheckShootingRequest", "get_ActionType");
        static auto set_PhotoActivityId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCheckShootingRequest", "set_PhotoActivityId");
        static auto set_PhotoMusicId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                              "PhotoCheckShootingRequest", "set_PhotoMusicId");
        static auto set_PhotoStageId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                              "PhotoCheckShootingRequest", "set_PhotoStageId");
        if (!get_ActionType || !set_PhotoActivityId || !set_PhotoMusicId || !set_PhotoStageId) return false;

        auto actionType = get_ActionType->Invoke<int>(request);
        if (actionType == 1 || actionType == 2) {
            set_PhotoActivityId->Invoke<void>(request, Il2cppString::New("photo_activity-studio-00"));
            set_PhotoMusicId->Invoke<void>(request, Il2cppString::New(""));
            set_PhotoStageId->Invoke<void>(request, Il2cppString::New(""));
            Log::Debug("ReplaceSolisPhotoCheckConditionIds: activity check uses photo_activity-studio-00");
            return true;
        }
        if (actionType != 3) return false;  // PhotoShootingActionType_Quest

        set_PhotoActivityId->Invoke<void>(request, Il2cppString::New(""));
        set_PhotoMusicId->Invoke<void>(request, Il2cppString::New("music-hsm-001"));
        set_PhotoStageId->Invoke<void>(request, Il2cppString::New("stage-live-hall-00-00"));
        Log::Debug("ReplaceSolisPhotoCheckConditionIds: quest check uses music-hsm-001/stage-live-hall-00-00");
        return true;
    }

    void NormalizeSolisReplacementCount(std::vector<std::string>& ids, int targetCount) {
        if (targetCount <= 0 || ids.empty()) return;
        if (static_cast<int>(ids.size()) == targetCount) return;

        std::vector<std::string> normalized{};
        normalized.reserve(targetCount);
        for (int i = 0; i < targetCount; ++i) {
            normalized.emplace_back(ids[i % ids.size()]);
        }
        ids = std::move(normalized);
    }

    bool ReplaceSolisSingleShootingRequestIds(void* request, Il2cppString* characterId,
                                              UnityResolve::Method* set_CostumeId,
                                              UnityResolve::Method* set_HairId) {
        if (!request || !characterId || !set_CostumeId || !set_HairId) return false;

        auto characterIds = NewSolisStringList({characterId->ToString()});
        std::vector<std::string> safeCostumeIds{};
        std::vector<std::string> safeHairIds{};
        if (!GetSolisDefaultLiveIdVectors(characterIds, safeCostumeIds, safeHairIds) ||
            safeCostumeIds.empty() || safeHairIds.empty()) {
            return false;
        }

        set_CostumeId->Invoke<void>(request, Il2cppString::New(safeCostumeIds[0]));
        set_HairId->Invoke<void>(request, Il2cppString::New(safeHairIds[0]));
        Log::DebugFmt("ReplaceSolisSingleShootingRequestIds result: costume=%s hair=%s",
                      safeCostumeIds[0].c_str(), safeHairIds[0].c_str());
        return true;
    }

    Il2cppString* GetFirstSolisStringFromList(void* list) {
        if (!list) return nullptr;
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(list);
        if (editor.get_Count() <= 0) return nullptr;
        return editor.get_Item(0);
    }

    bool SolisStringListContains(void* list, const std::string& id) {
        if (!list || id.empty()) return false;
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> editor(list);
        for (auto item : editor) {
            if (item && item->ToString() == id) return true;
        }
        return false;
    }

    bool SolisStringListContainsAny(void* list, void* ids) {
        if (!list || !ids) return false;
        Il2cppUtils::Tools::CSListEditor<Il2cppString*> idEditor(ids);
        for (auto id : idEditor) {
            if (id && SolisStringListContains(list, id->ToString())) return true;
        }
        return false;
    }

    // ---------------------------------------------------------------------------
    // Love (MoshiKoi) refresh
    //
    // The private server resets the Love route to its first episode and records a
    // cleared ending when Love:Finish reaches an ending. The client only refetches
    // Love:Top after a non-ending finish, so the episode list keeps the old route.
    // The title/character-select screens also keep a cached List<LoveInfo> whose
    // StoryEndInfo.Unlocked flags are never refreshed. These hooks reuse the
    // client's own Love:Top request after an ending and mark the matching cached
    // ending entries as unlocked.
    // ---------------------------------------------------------------------------
    namespace LoveRefresh {
        using Il2cppString = UnityResolve::UnityType::String;

        std::mutex fieldMutex;
        std::unordered_map<std::string, UnityResolve::Field*> fieldCache;
        // Field names already reported as missing. Misses are not cached (a class
        // may not be initialized yet), but logging every retry would flood the log.
        std::unordered_set<std::string> loggedFieldMisses;

        UnityResolve::Field* FindField(const char* nameSpace, const char* className, const char* fieldName) {
            const std::string key = std::string(nameSpace) + "::" + className + "." + fieldName;
            {
                std::lock_guard<std::mutex> lock(fieldMutex);
                const auto it = fieldCache.find(key);
                if (it != fieldCache.end()) return it->second;
            }

            const auto klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", nameSpace, className);
            const auto field = klass ? klass->Get<UnityResolve::Field>(fieldName) : nullptr;
            if (!field) {
                bool shouldLog = false;
                {
                    std::lock_guard<std::mutex> lock(fieldMutex);
                    shouldLog = loggedFieldMisses.insert(key).second;
                }
                if (shouldLog) Log::ErrorFmt("LoveRefresh: field %s not found", key.c_str());
                // A miss may be transient (class not initialized yet), so retry on
                // the next lookup instead of poisoning the cache with nullptr.
                return nullptr;
            }

            std::lock_guard<std::mutex> lock(fieldMutex);
            fieldCache.emplace(key, field);
            return field;
        }

        bool IsInstanceOf(void* obj, const char* className) {
            if (!obj || !className) return false;
            const auto klass = Il2cppUtils::get_class_from_instance(obj);
            return klass && klass->name && std::string(klass->name) == className;
        }

        std::string ReadStringField(void* obj, UnityResolve::Field* field) {
            if (!obj || !field) return {};
            const auto value = Il2cppUtils::ClassGetFieldValue<Il2cppString*>(obj, field);
            return value ? value->ToString() : std::string{};
        }

        struct PendingUnlock {
            std::string loveId;
            std::string endId;
            std::string endName;
        };

        std::mutex pendingMutex;
        std::vector<PendingUnlock> pendingUnlocks;
        constexpr std::size_t kMaxPendingUnlocks = 64;

        // The presenter is a managed object. A raw pointer would let the GC move or
        // collect it and would dangle once the window closes, so root it through an
        // il2cpp GC handle (0 means "none"). Resolve the exports by name like the
        // plugin's other il2cpp interop.
        std::mutex presenterMutex;
        std::uint32_t loveWindowPresenterHandle = 0;
        // Extra-love assets already preloaded for the cached presenter (guarded by
        // presenterMutex; reset whenever the cached presenter changes or clears).
        std::set<std::string> earlyPreloadedAssets;

        std::atomic<bool> loveTopRefreshPending{false};
        std::atomic<int> loveTopRefreshCount{0};

        // Real LoveId of the achievement dialog currently being populated. Its
        // ChangeColor(loveId) runs immediately before SetAchievementStatusListItemModels,
        // so this scopes pending unlocks to that love instead of matching every love.
        std::mutex achievementDialogMutex;
        std::string achievementDialogLoveId;

        void SetAchievementDialogLoveId(void* loveIdString) {
            const auto loveId = loveIdString
                    ? static_cast<Il2cppString*>(loveIdString)->ToString() : std::string{};
            std::lock_guard<std::mutex> lock(achievementDialogMutex);
            achievementDialogLoveId = loveId;
        }

        std::string GetAchievementDialogLoveId() {
            std::lock_guard<std::mutex> lock(achievementDialogMutex);
            return achievementDialogLoveId;
        }

        void ReleasePresenterHandle(std::uint32_t handle) {
            if (handle) UnityResolve::Invoke<void>("il2cpp_gchandle_free", handle);
        }

        void CaptureLoveWindowPresenter(void* self) {
            if (!self) return;

            std::uint32_t staleHandle = 0;
            {
                std::lock_guard<std::mutex> lock(presenterMutex);
                if (loveWindowPresenterHandle &&
                    UnityResolve::Invoke<void*>("il2cpp_gchandle_get_target", loveWindowPresenterHandle) == self) {
                    return;
                }
                staleHandle = loveWindowPresenterHandle;
                loveWindowPresenterHandle = 0;
                earlyPreloadedAssets.clear();
            }
            ReleasePresenterHandle(staleHandle);

            const auto handle = UnityResolve::Invoke<std::uint32_t>("il2cpp_gchandle_new", self, true);
            if (!handle) {
                Log::Error("LoveRefresh: il2cpp_gchandle_new failed; LoveWindowPresenter not rooted");
                return;
            }

            std::uint32_t replacedHandle = 0;
            {
                std::lock_guard<std::mutex> lock(presenterMutex);
                replacedHandle = loveWindowPresenterHandle;
                loveWindowPresenterHandle = handle;
            }
            ReleasePresenterHandle(replacedHandle);
        }

        void* GetLoveWindowPresenter() {
            std::lock_guard<std::mutex> lock(presenterMutex);
            return loveWindowPresenterHandle
                    ? UnityResolve::Invoke<void*>("il2cpp_gchandle_get_target", loveWindowPresenterHandle)
                    : nullptr;
        }

        void ClearLoveWindowPresenter() {
            std::uint32_t handle = 0;
            {
                std::lock_guard<std::mutex> lock(presenterMutex);
                handle = loveWindowPresenterHandle;
                loveWindowPresenterHandle = 0;
                earlyPreloadedAssets.clear();
            }
            if (handle) {
                ReleasePresenterHandle(handle);
                Log::Info("LoveRefresh: cleared cached LoveWindowPresenter");
            }
        }

        void ClearLoveWindowPresenterIfMatches(void* self) {
            if (!self) return;

            std::uint32_t handle = 0;
            {
                std::lock_guard<std::mutex> lock(presenterMutex);
                if (loveWindowPresenterHandle &&
                    UnityResolve::Invoke<void*>("il2cpp_gchandle_get_target", loveWindowPresenterHandle) == self) {
                    handle = loveWindowPresenterHandle;
                    loveWindowPresenterHandle = 0;
                    earlyPreloadedAssets.clear();
                }
            }
            if (handle) {
                ReleasePresenterHandle(handle);
                Log::Info("LoveRefresh: cleared cached LoveWindowPresenter on close");
            }
        }

        void AddPendingUnlock(const std::string& loveId, const std::string& endId, const std::string& endName) {
            // Every pending entry is scoped to a love; an entry without a love id could
            // only ever match by name, which would span every love.
            if (loveId.empty()) return;
            if (endId.empty() && endName.empty()) return;

            std::lock_guard<std::mutex> lock(pendingMutex);
            for (const auto& pending : pendingUnlocks) {
                if (pending.loveId == loveId && pending.endId == endId && pending.endName == endName) return;
            }
            if (pendingUnlocks.size() >= kMaxPendingUnlocks) {
                pendingUnlocks.erase(pendingUnlocks.begin());
            }
            pendingUnlocks.push_back({loveId, endId, endName});
        }

        bool MatchesPending(const PendingUnlock& pending, const std::string& loveId,
                            const std::string& endId, const std::string& /*endName*/) {
            // Pending entries always carry a love id, so an entry without one is stale
            // and must never match. A caller that can name the love has to agree with
            // the entry; a caller that cannot (loveId empty) matches by ending id only.
            if (pending.loveId.empty() || pending.endId.empty()) return false;
            if (pending.endId != endId) return false;
            if (!loveId.empty() && pending.loveId != loveId) return false;
            return true;
        }

        bool ApplyPendingToStoryEndInfo(void* endInfo, const std::string& loveId,
                                        const std::vector<PendingUnlock>& pendingSnapshot) {
            if (!endInfo || !IsInstanceOf(endInfo, "LoveStoryEndInfo")) return false;

            // Resolved once: this runs per ending entry on every list access. Only
            // successful lookups are cached; a null handle must be retried because
            // the class may not be initialized yet.
            static UnityResolve::Field* endIdField = nullptr;
            static UnityResolve::Field* endNameField = nullptr;
            static UnityResolve::Field* unlockedField = nullptr;
            if (!endIdField) endIdField = FindField("Solis.Common.Proto.Api", "LoveStoryEndInfo", "id_");
            if (!endNameField) endNameField = FindField("Solis.Common.Proto.Api", "LoveStoryEndInfo", "name_");
            if (!unlockedField) unlockedField = FindField("Solis.Common.Proto.Api", "LoveStoryEndInfo", "unlocked_");
            if (!endIdField || !endNameField || !unlockedField) return false;

            const auto endId = ReadStringField(endInfo, endIdField);
            const auto endName = ReadStringField(endInfo, endNameField);
            bool matched = false;
            for (const auto& pending : pendingSnapshot) {
                if (MatchesPending(pending, loveId, endId, endName)) {
                    matched = true;
                    break;
                }
            }
            if (!matched) return false;

            if (Il2cppUtils::ClassGetFieldValue<bool>(endInfo, unlockedField)) return false;
            Il2cppUtils::ClassSetFieldValue(endInfo, unlockedField, true);
            return true;
        }

        std::vector<PendingUnlock> SnapshotPendingUnlocks() {
            std::lock_guard<std::mutex> lock(pendingMutex);
            return pendingUnlocks;
        }

        void ApplyPendingUnlocksToLoveInfo(void* loveInfo, const std::vector<PendingUnlock>& pendingSnapshot) {
            if (!loveInfo || !IsInstanceOf(loveInfo, "LoveInfo")) return;
            if (pendingSnapshot.empty()) return;

            const auto storyEndInfosField = FindField("Solis.Common.Proto.Api", "LoveInfo", "storyEndInfos_");
            const auto loveIdField = FindField("Solis.Common.Proto.Api", "LoveInfo", "loveId_");
            if (!storyEndInfosField || !loveIdField) return;

            const auto loveId = ReadStringField(loveInfo, loveIdField);
            const auto storyEndInfos = Il2cppUtils::ClassGetFieldValue<void*>(loveInfo, storyEndInfosField);
            if (!storyEndInfos) return;

            Il2cppUtils::Tools::CSListEditor<void*> editor(storyEndInfos);
            const int count = editor.get_Count();
            if (count <= 0 || count > 1000) return;

            int marked = 0;
            for (int i = 0; i < count; ++i) {
                if (ApplyPendingToStoryEndInfo(editor.get_Item(i), loveId, pendingSnapshot)) {
                    ++marked;
                }
            }

            if (marked > 0) {
                Log::InfoFmt("LoveRefresh: marked %d ending(s) unlocked in cached LoveInfo", marked);
            }
        }

        // Single-love entry point (a lone LoveInfo handed over by a hook): snapshot
        // once for this call. List callers use the overload above so the pending
        // list is copied once per list instead of once per love.
        void ApplyPendingUnlocksToLoveInfo(void* loveInfo) {
            ApplyPendingUnlocksToLoveInfo(loveInfo, SnapshotPendingUnlocks());
        }

        void ApplyPendingUnlocksToList(void* loveInfos) {
            if (!loveInfos || !IsInstanceOf(loveInfos, "List`1")) return;

            const auto pendingSnapshot = SnapshotPendingUnlocks();
            if (pendingSnapshot.empty()) return;

            Il2cppUtils::Tools::CSListEditor<void*> editor(loveInfos);
            const int count = editor.get_Count();
            if (count <= 0 || count > 1000) return;
            for (int i = 0; i < count; ++i) {
                ApplyPendingUnlocksToLoveInfo(editor.get_Item(i), pendingSnapshot);
            }
        }

        // The achievement dialog receives the story end list right before it
        // builds its cells; this is the reliable point to reflect a fresh clear
        // even when the surrounding screen kept its old cell views.
        void ApplyPendingUnlocksToStoryEndInfoList(void* storyEndInfos) {
            if (!storyEndInfos) return;

            const auto pendingSnapshot = SnapshotPendingUnlocks();
            if (pendingSnapshot.empty()) return;

            // The dialog's ChangeColor(loveId) ran right before this call; use that
            // love so one love's unlocks cannot mark another love's endings.
            const auto loveId = GetAchievementDialogLoveId();

            Il2cppUtils::Tools::CSListEditor<void*> editor(storyEndInfos);
            const int count = editor.get_Count();
            if (count <= 0 || count > 1000) return;

            int marked = 0;
            for (int i = 0; i < count; ++i) {
                if (ApplyPendingToStoryEndInfo(editor.get_Item(i), loveId, pendingSnapshot)) {
                    ++marked;
                }
            }

            if (marked > 0) {
                Log::InfoFmt("LoveRefresh: marked %d ending(s) unlocked for achievement dialog", marked);
            }
        }

        // Returns true when a finish the original EvaluateEndAsync classified as an
        // ending actually cleared, so the caller refreshes Love:Top. Unlocks are only
        // queued when they can be scoped to a love id.
        bool RecordEndingUnlocks(void* finishResponse, bool isEnding) {
            if (!isEnding) return false;
            if (!finishResponse || !IsInstanceOf(finishResponse, "LoveFinishResponse")) return false;

            const auto storyEndNameField = FindField("Solis.Common.Proto.Api", "LoveFinishResponse", "storyEndName_");
            const auto commonResponseField = FindField("Solis.Common.Proto.Api", "LoveFinishResponse", "commonResponse_");
            const auto updatedDataField = FindField("Solis.Common.Proto.Api", "CommonResponse", "updatedData_");
            const auto lovesField = FindField("Solis.Common.Proto.Api", "UpdatedData", "loves_");
            const auto userLoveIdField = FindField("Solis.Common.Proto.Transaction", "UserLove", "loveId_");
            const auto unlockedIdsField = FindField("Solis.Common.Proto.Transaction", "UserLove", "unlockedLoveStoryEndIDs_");

            const auto endName = ReadStringField(finishResponse, storyEndNameField);

            bool recordedIds = false;
            const auto commonResponse = commonResponseField
                    ? Il2cppUtils::ClassGetFieldValue<void*>(finishResponse, commonResponseField) : nullptr;
            const auto updatedData = (commonResponse && updatedDataField)
                    ? Il2cppUtils::ClassGetFieldValue<void*>(commonResponse, updatedDataField) : nullptr;
            const auto loves = (updatedData && lovesField)
                    ? Il2cppUtils::ClassGetFieldValue<void*>(updatedData, lovesField) : nullptr;

            if (loves && userLoveIdField && unlockedIdsField) {
                Il2cppUtils::Tools::CSListEditor<void*> loveEditor(loves);
                const int loveCount = loveEditor.get_Count();
                for (int i = 0; i < loveCount && i < 1000; ++i) {
                    const auto userLove = loveEditor.get_Item(i);
                    if (!userLove) continue;

                    const auto loveId = ReadStringField(userLove, userLoveIdField);
                    const auto unlockedIds = Il2cppUtils::ClassGetFieldValue<void*>(userLove, unlockedIdsField);
                    if (!unlockedIds) continue;

                    Il2cppUtils::Tools::CSListEditor<Il2cppString*> idEditor(unlockedIds);
                    const int idCount = idEditor.get_Count();
                    for (int j = 0; j < idCount && j < 1000; ++j) {
                        const auto endId = idEditor.get_Item(j);
                        if (!endId) continue;
                        const auto id = endId->ToString();
                        if (id.empty()) continue;
                        AddPendingUnlock(loveId, id, {});
                        recordedIds = true;
                    }
                }
            }

            // LoveFinishResponse carries no LoveId, so an ending name on its own cannot
            // be attributed to a love. Queueing it would unlock the same-named ending
            // of every love, so drop it and record a single log line instead. The clear
            // itself still happened, so the caller keeps its Love:Top refresh.
            if (!recordedIds) {
                if (endName.empty()) {
                    Log::Info("LoveRefresh: ending finish carried no unlock ids and no StoryEndName, nothing queued");
                    return false;
                }
                Log::InfoFmt("LoveRefresh: ending finish could not be attributed to a love id (StoryEndName=%s)",
                             endName.c_str());
                return true;
            }

            // The cached list is deliberately not touched here: the title screen
            // model may already be destroyed by the adv player. Pending entries
            // are applied on the next live access (get_LoveInfos, character
            // select transition, achievement dialog, cell bind).
            Log::Info("LoveRefresh: ending recorded (from unlock ids)");
            return true;
        }

        void RequestLoveTopRefresh() {
            if (!Config::privateServerEnabled) return;

            const auto presenter = GetLoveWindowPresenter();
            if (!presenter) {
                Log::Error("LoveRefresh: LoveWindowPresenter not captured, skipping Love:Top refresh");
                return;
            }
            if (!IsInstanceOf(presenter, "LoveWindowPresenter")) {
                Log::Error("LoveRefresh: stale LoveWindowPresenter, skipping Love:Top refresh");
                ClearLoveWindowPresenter();
                return;
            }

            static const auto requestMethod = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter",
                    "RequestLoveTopResponseAsync", {"*"});
            if (!requestMethod || !requestMethod->function) {
                Log::Error("LoveRefresh: LoveWindowPresenter.RequestLoveTopResponseAsync not found");
                return;
            }

            loveTopRefreshPending.store(true);
            SolisCancellationToken cancellationToken{};
            // il2cpp instance methods take a trailing MethodInfo*. Passing null is
            // safe here (the async starter does not need it) and keeps the raw
            // function-pointer call ABI-correct.
            SolisUniTask request{};
            try {
                request = requestMethod->Invoke<SolisUniTask>(
                        presenter, cancellationToken, static_cast<void*>(nullptr));
            } catch (...) {
                request = {};
            }
            // A failed/throwing invoke leaves a default task (null source). Do not
            // leave the pending flag armed, or the next unrelated Top would consume it.
            if (!request.source) {
                loveTopRefreshPending.store(false);
                Log::Error("LoveRefresh: Love:Top refresh request failed; pending flag reset");
                return;
            }
            Log::InfoFmt("LoveRefresh: requested Love:Top refresh after ending (#%d)",
                         loveTopRefreshCount.fetch_add(1) + 1);
        }

        // Extra loves (LoveBaseType.Extra = 2, e.g. MoshiKoi "love-extra-25-0426")
        // read their loading-screen logo/icon/background only from the window's
        // ReusableAssetKeeper (GetExtraLoadingData / GetExtraBackgroundTexture).
        // The client fills that cache only in LoadExtraDataAsync, which is called
        // solely from LoveExtraTitleScreenPresenter (the Home event-banner entry).
        // The private server lists extras in the normal Love menu instead, so the
        // standard SetLoveInfoAsync path never loads them and the logo stays blank.
        // Start the client's own LoadExtraDataAsync (fire-and-forget; it only loads
        // assets into the keeper) whenever an extra love is set on the window.
        constexpr int kLoveBaseTypeExtra = 2;

        void PreloadExtraLoveData(void* presenter, void* loveInfo, SolisCancellationToken cancellationToken) {
            if (!Config::privateServerEnabled) return;
            if (!presenter || !loveInfo) return;
            if (!IsInstanceOf(presenter, "LoveWindowPresenter") || !IsInstanceOf(loveInfo, "LoveInfo")) return;

            const auto baseTypeField = FindField("Solis.Common.Proto.Api", "LoveInfo", "baseType_");
            if (!baseTypeField) return;
            const auto baseType = Il2cppUtils::ClassGetFieldValue<int32_t>(loveInfo, baseTypeField);
            if (baseType != kLoveBaseTypeExtra) return;

            const auto assetIdField = FindField("Solis.Common.Proto.Api", "LoveInfo", "assetId_");
            const auto loveIdField = FindField("Solis.Common.Proto.Api", "LoveInfo", "loveId_");
            const auto assetId = ReadStringField(loveInfo, assetIdField);
            const auto loveId = ReadStringField(loveInfo, loveIdField);
            if (assetId.empty()) {
                Log::ErrorFmt("LoveExtra: %s has no AssetId, skipping extra data preload", loveId.c_str());
                return;
            }

            static const auto loadMethod = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter",
                    "LoadExtraDataAsync", {"*", "*"});
            if (!loadMethod || !loadMethod->function) {
                Log::Error("LoveExtra: LoveWindowPresenter.LoadExtraDataAsync not found");
                return;
            }

            SolisUniTask task{};
            try {
                task = loadMethod->Invoke<SolisUniTask>(
                        presenter, loveInfo, cancellationToken, static_cast<void*>(nullptr));
            } catch (...) {
                task = {};
            }
            if (!task.source) {
                // A synchronously completed UniTask also has a null source, so this
                // is informational rather than a failure.
                Log::InfoFmt("LoveExtra: LoadExtraDataAsync returned a completed task for %s (asset %s)",
                             loveId.c_str(), assetId.c_str());
                return;
            }
            Log::InfoFmt("LoveExtra: started extra data preload for %s (asset %s)",
                         loveId.c_str(), assetId.c_str());
        }

        // A fresh Love window starts with an empty asset keeper, and the extra
        // love's front loading screen is short, so loading only when the love is
        // opened makes the logo pop in right before that screen fades. Start the
        // preload as soon as the Love menu has its list, so the keeper is filled
        // before the user picks the extra love. Once per window and asset.
        void PreloadExtraLovesFromList(void* loveInfos, const char* when) {
            if (!Config::privateServerEnabled) return;
            if (!loveInfos || !IsInstanceOf(loveInfos, "List`1")) return;
            Il2cppUtils::Tools::CSListEditor<void*> editor(loveInfos);
            const int count = editor.get_Count();
            if (count <= 0 || count > 1000) return;

            const auto baseTypeField = FindField("Solis.Common.Proto.Api", "LoveInfo", "baseType_");
            const auto assetIdField = FindField("Solis.Common.Proto.Api", "LoveInfo", "assetId_");
            if (!baseTypeField || !assetIdField) return;

            void* presenter = nullptr;
            for (int i = 0; i < count; ++i) {
                const auto loveInfo = editor.get_Item(i);
                if (!loveInfo || !IsInstanceOf(loveInfo, "LoveInfo")) continue;
                if (Il2cppUtils::ClassGetFieldValue<int32_t>(loveInfo, baseTypeField) != kLoveBaseTypeExtra) continue;
                const auto assetId = ReadStringField(loveInfo, assetIdField);
                if (assetId.empty()) continue;
                if (!presenter) {
                    presenter = GetLoveWindowPresenter();
                    if (!presenter) {
                        Log::InfoFmt("LoveExtra: no Love window yet, skipping early preload (%s)", when);
                        return;
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(presenterMutex);
                    if (!earlyPreloadedAssets.insert(assetId).second) continue;
                }
                Log::InfoFmt("LoveExtra: early preload of %s (%s)", assetId.c_str(), when);
                PreloadExtraLoveData(presenter, loveInfo, SolisCancellationToken{});
            }
        }

        // SetLoveInfoAsync copies the extra textures into the window's front
        // loading screen synchronously, right after the preload above starts. When
        // the window is fresh (e.g. opened from the Home Idol page) the async load
        // has not finished yet, so the copy is empty. Re-copy them from the keeper
        // just before the loading screen is shown, when the load has completed.
        struct ExtraLoadingTextures {
            void* logo;
            void* icon;
        };

        // loading == nullptr means "whatever front loading the presenter's view owns"
        // (used when the preload finishes while the loading screen is up).
        void RefreshExtraFrontLoading(void* presenter, void* loading, const char* when) {
            if (!Config::privateServerEnabled) return;
            if (!presenter || !IsInstanceOf(presenter, "LoveWindowPresenter")) return;

            static const auto getView = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "get_View");
            static const auto getLoadingData = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "GetExtraLoadingData");
            static const auto getBackground = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "GetExtraBackgroundTexture");
            static const auto setExtraData = Il2cppUtils::GetMethod(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveFullScreenLoading", "SetExtraData",
                    {"*", "*", "*"});
            if (!getView || !getView->function || !getLoadingData || !getLoadingData->function ||
                !getBackground || !getBackground->function || !setExtraData || !setExtraData->function) {
                Log::Error("LoveExtra: front loading refresh methods not found");
                return;
            }

            try {
                // Only touch the loading screen that belongs to the cached window.
                const auto view = getView->Invoke<void*>(presenter, static_cast<void*>(nullptr));
                const auto frontLoadingField = FindField("Solis.OutGame", "LoveWindowView", "_frontLoading");
                if (!view || !frontLoadingField) return;
                const auto frontLoading = Il2cppUtils::ClassGetFieldValue<void*>(view, frontLoadingField);
                if (!frontLoading || !IsInstanceOf(frontLoading, "LoveFullScreenLoading")) return;
                if (loading && frontLoading != loading) return;

                const auto baseTypeField = FindField("Solis.OutGame", "LoveFullScreenLoading", "_baseType");
                if (!baseTypeField) return;
                if (Il2cppUtils::ClassGetFieldValue<int32_t>(frontLoading, baseTypeField) != kLoveBaseTypeExtra) return;

                const auto textures = getLoadingData->Invoke<ExtraLoadingTextures>(
                        presenter, static_cast<void*>(nullptr));
                if (!textures.logo) {
                    Log::InfoFmt("LoveExtra: extra logo not loaded yet (%s)", when);
                    return;
                }
                const auto background = getBackground->Invoke<void*>(presenter, static_cast<void*>(nullptr));
                setExtraData->Invoke<void>(frontLoading, background, textures.logo, textures.icon,
                                           static_cast<void*>(nullptr));
                Log::InfoFmt("LoveExtra: refreshed extra logo on the front loading screen (%s)", when);
            } catch (...) {
                Log::Error("LoveExtra: front loading refresh threw; leaving loading screen as is");
            }
        }

        // The front loading screen is shown ~immediately after SetLoveInfoAsync, long
        // before the preload finishes, so also refresh when LoadExtraDataAsync's state
        // machine (<LoadExtraDataAsync>d__NN, a struct) completes. Its MoveNext gets the
        // unboxed struct, so il2cpp field offsets (which include the object header)
        // are rebased by two pointers.
        struct LoadExtraStateMachineLayout {
            int stateOffset = -1;
            int thisOffset = -1;
        };
        LoadExtraStateMachineLayout loadExtraLayout;

        void* ResolveLoadExtraMoveNext() {
            const auto presenterClass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter");
            if (!presenterClass || !presenterClass->address) return nullptr;
            const auto nested = Il2cppUtils::find_nested_class(presenterClass->address, [](void* klass) {
                const auto name = static_cast<Il2cppUtils::Il2CppClassHead*>(klass)->name;
                return name && std::string_view(name).starts_with("<LoadExtraDataAsync>d__");
            });
            if (!nested) {
                Log::Error("LoveExtra: <LoadExtraDataAsync> state machine not found");
                return nullptr;
            }
            const auto stateField = UnityResolve::Invoke<void*>("il2cpp_class_get_field_from_name", nested, "<>1__state");
            const auto thisField = UnityResolve::Invoke<void*>("il2cpp_class_get_field_from_name", nested, "<>4__this");
            const bool isValueType = UnityResolve::Invoke<bool>("il2cpp_class_is_valuetype", nested);
            if (!stateField || !thisField || !isValueType) {
                Log::Error("LoveExtra: <LoadExtraDataAsync> state machine layout unexpected");
                return nullptr;
            }
            constexpr int kHeader = static_cast<int>(2 * sizeof(void*));
            loadExtraLayout.stateOffset = UnityResolve::Invoke<int>("il2cpp_field_get_offset", stateField) - kHeader;
            loadExtraLayout.thisOffset = UnityResolve::Invoke<int>("il2cpp_field_get_offset", thisField) - kHeader;
            if (loadExtraLayout.stateOffset < 0 || loadExtraLayout.thisOffset < 0) {
                loadExtraLayout = {};
                Log::Error("LoveExtra: <LoadExtraDataAsync> state machine offsets invalid");
                return nullptr;
            }
            const auto moveNext = Il2cppUtils::il2cpp_class_get_method_pointer_from_name(nested, "MoveNext", 0);
            return reinterpret_cast<void*>(moveNext);
        }

        void OnLoadExtraMoveNext(void* stateMachine) {
            if (!Config::privateServerEnabled || !stateMachine) return;
            if (loadExtraLayout.stateOffset < 0 || loadExtraLayout.thisOffset < 0) return;
            const auto base = static_cast<std::byte*>(stateMachine);
            int32_t state;
            void* presenter;
            std::memcpy(&state, base + loadExtraLayout.stateOffset, sizeof(state));
            std::memcpy(&presenter, base + loadExtraLayout.thisOffset, sizeof(presenter));
            if (state != -2 || !presenter) return;  // -2: finished (success or fault)
            if (presenter != GetLoveWindowPresenter()) return;
            RefreshExtraFrontLoading(presenter, nullptr, "preload finished");
        }
    }

    DEFINE_HOOK(void*, LoveWindowPresenter_get_Model, (void* self, void* mtd)) {
        const auto ret = LoveWindowPresenter_get_Model_Orig(self, mtd);
        LoveRefresh::CaptureLoveWindowPresenter(self);
        return ret;
    }

    DEFINE_HOOK(void*, LoveWindowPresenter_GetLoveTopResponse, (void* self, void* mtd)) {
        const auto ret = LoveWindowPresenter_GetLoveTopResponse_Orig(self, mtd);
        LoveRefresh::CaptureLoveWindowPresenter(self);
        return ret;
    }

    DEFINE_HOOK(SolisUniTask, LoveWindowPresenter_InitializeAsync,
                (void* self, void* param, SolisCancellationToken cancellationToken, void* mtd)) {
        LoveRefresh::CaptureLoveWindowPresenter(self);
        return LoveWindowPresenter_InitializeAsync_Orig(self, param, cancellationToken, mtd);
    }

    // Close path for the window that was cached above. The async state machine
    // (<OnCloseOutAsync>d__34) keeps the presenter alive, so clearing the rooted
    // pointer right after the original starts is safe.
    DEFINE_HOOK(SolisUniTask, LoveWindowPresenter_OnCloseOutAsync,
                (void* self, void* info, SolisCancellationToken cancellationToken, void* mtd)) {
        const auto ret = LoveWindowPresenter_OnCloseOutAsync_Orig(self, info, cancellationToken, mtd);
        LoveRefresh::ClearLoveWindowPresenterIfMatches(self);
        return ret;
    }

    // Standard Love-menu entry (LoveGameStartScreenPresenterBase.MoveLoveHomeScreenAsync
    // -> SetLoveInfoAsync). Kick off the extra-love asset preload before the
    // original runs so the keeper is filled by the time the loading screen reads it.
    DEFINE_HOOK(SolisUniTask, LoveWindowPresenter_SetLoveInfoAsync,
                (void* self, void* loveInfo, SolisCancellationToken cancellationToken, void* mtd)) {
        LoveRefresh::PreloadExtraLoveData(self, loveInfo, cancellationToken);
        return LoveWindowPresenter_SetLoveInfoAsync_Orig(self, loveInfo, cancellationToken, mtd);
    }

    DEFINE_HOOK(void, LoveFullScreenLoading_StartLoading, (void* self, void* mtd)) {
        LoveRefresh::RefreshExtraFrontLoading(LoveRefresh::GetLoveWindowPresenter(), self, "StartLoading");
        LoveFullScreenLoading_StartLoading_Orig(self, mtd);
    }

    DEFINE_HOOK(void, LoveWindowPresenter_LoadExtraDataAsync_MoveNext, (void* self, void* mtd)) {
        LoveWindowPresenter_LoadExtraDataAsync_MoveNext_Orig(self, mtd);
        LoveRefresh::OnLoadExtraMoveNext(self);
    }

    DEFINE_HOOK(void, LoveWindowModel_SetLoveTopResponse, (void* self, void* response, void* mtd)) {
        LoveWindowModel_SetLoveTopResponse_Orig(self, response, mtd);
        if (!Config::privateServerEnabled) return;
        if (!LoveRefresh::loveTopRefreshPending.exchange(false)) return;

        int episodeCount = 0;
        const auto episodeIdsField = LoveRefresh::FindField(
                "Solis.Common.Proto.Api", "LoveTopResponse", "storyEpisodeIds_");
        const auto episodeIds = (response && episodeIdsField)
                ? Il2cppUtils::ClassGetFieldValue<void*>(response, episodeIdsField) : nullptr;
        if (episodeIds) {
            Il2cppUtils::Tools::CSListEditor<LoveRefresh::Il2cppString*> editor(episodeIds);
            episodeCount = editor.get_Count();
        }
        Log::InfoFmt("LoveRefresh: Love:Top response applied after ending (episodes=%d)", episodeCount);
    }

    DEFINE_HOOK(bool, LoveAdvPlayerScreenPresenter_EvaluateEndAsync,
                (void* self, void* finishResponse, void* mtd)) {
        const auto isEnding = LoveAdvPlayerScreenPresenter_EvaluateEndAsync_Orig(self, finishResponse, mtd);
        if (!Config::privateServerEnabled) return isEnding;

        if (LoveRefresh::RecordEndingUnlocks(finishResponse, isEnding)) {
            LoveRefresh::RequestLoveTopRefresh();
        }
        return isEnding;
    }

    DEFINE_HOOK(void*, LoveTitleScreenModelBase_get_LoveInfos, (void* self, void* mtd)) {
        const auto loveInfos = LoveTitleScreenModelBase_get_LoveInfos_Orig(self, mtd);
        if (Config::privateServerEnabled && loveInfos) {
            LoveRefresh::ApplyPendingUnlocksToList(loveInfos);
        }
        return loveInfos;
    }

    // The Love menu's title screen builds its model from the full LoveInfo list
    // when it opens, seconds before the user can start a love.
    DEFINE_HOOK(void, LoveTitleScreenModel_ctor, (void* self, void* loveInfos, void* mtd)) {
        LoveTitleScreenModel_ctor_Orig(self, loveInfos, mtd);
        if (Config::privateServerEnabled && loveInfos) {
            LoveRefresh::PreloadExtraLovesFromList(loveInfos, "title screen");
        }
    }

    DEFINE_HOOK(void, LoveTitleScreenPresenter_MoveLoveCharacterSelectScreen,
                (void* self, void* loveInfos, void* mtd)) {
        if (Config::privateServerEnabled && loveInfos) {
            LoveRefresh::ApplyPendingUnlocksToList(loveInfos);
        }
        LoveTitleScreenPresenter_MoveLoveCharacterSelectScreen_Orig(self, loveInfos, mtd);
    }

    DEFINE_HOOK(void, LoveCharacterSelectSnapListCellView_SetAchievementView,
                (void* self, void* loveInfo, void* mtd)) {
        if (Config::privateServerEnabled) {
            LoveRefresh::ApplyPendingUnlocksToLoveInfo(loveInfo);
        }
        LoveCharacterSelectSnapListCellView_SetAchievementView_Orig(self, loveInfo, mtd);
    }

    // The dialog's b__0 calls ChangeColor(loveInfo.LoveId) immediately before
    // SetAchievementStatusListItemModels(loveInfo.StoryEndInfos); remember the
    // real id so the apply pass is scoped to that love.
    DEFINE_HOOK(void, LoveAchievementStatusDialogPresenter_ChangeColor,
                (void* self, void* loveId, void* mtd)) {
        if (Config::privateServerEnabled) {
            LoveRefresh::SetAchievementDialogLoveId(loveId);
        }
        LoveAchievementStatusDialogPresenter_ChangeColor_Orig(self, loveId, mtd);
    }

    DEFINE_HOOK(void, LoveAchievementStatusDialogPresenter_SetAchievementStatusListItemModels,
                (void* self, void* storyEndInfos, void* mtd)) {
        if (Config::privateServerEnabled) {
            LoveRefresh::ApplyPendingUnlocksToStoryEndInfoList(storyEndInfos);
        }
        LoveAchievementStatusDialogPresenter_SetAchievementStatusListItemModels_Orig(
                self, storyEndInfos, mtd);
    }

    std::string GetSolisSafePhotoExpressionId(void* characterIds, const std::string& currentExpressionId = "") {
        if (!characterIds) return currentExpressionId;

        Il2cppUtils::Tools::CSListEditor<Il2cppString*> characterEditor(characterIds);
        auto characterCount = characterEditor.get_Count();
        if (characterCount <= 0) return currentExpressionId;

        static auto get_PhotoExpressionMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                       "MasterManager", "get_PhotoExpressionMaster");
        static auto PhotoExpressionMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                       "Solis.Common.Master",
                                                                                       "PhotoExpressionMaster",
                                                                                       "GetAllWithSortByKey",
                                                                                       {"Solis.Common.Master.PhotoExpressionSortType"});
        static auto PhotoExpression_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                    "PhotoExpression", "get_Id");
        static auto PhotoExpression_get_CostumeTypeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                "Solis.Common.Proto.Master",
                                                                                "PhotoExpression", "get_CostumeTypeIds");
        static auto PhotoExpression_get_ForceCostumeTypeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                   "Solis.Common.Proto.Master",
                                                                                   "PhotoExpression", "get_ForceCostumeTypeId");
        static auto PhotoExpression_get_ImpossibleShootingCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                                "Solis.Common.Proto.Master",
                                                                                                "PhotoExpression",
                                                                                                "get_ImpossibleShootingCharacterIds");
        static auto PhotoExpression_GetMaxCharacterAmount = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                   "Solis.Common.Proto.Master",
                                                                                   "PhotoExpression",
                                                                                   "GetMaxCharacterAmount");
        if (!get_PhotoExpressionMaster || !PhotoExpressionMaster_GetAllWithSortByKey ||
            !PhotoExpression_get_Id || !PhotoExpression_get_ImpossibleShootingCharacterIds ||
            !PhotoExpression_GetMaxCharacterAmount) {
            Log::Error("GetSolisSafePhotoExpressionId failed: methods missing");
            return currentExpressionId;
        }

        auto master = get_PhotoExpressionMaster->Invoke<void*>(nullptr);
        auto expressionList = master ? PhotoExpressionMaster_GetAllWithSortByKey->Invoke<void*>(master, 0x0) : nullptr;
        if (!expressionList) return currentExpressionId;

        auto isExpressionSafe = [&](void* expression, bool requireNoCostumeType) -> bool {
            if (!expression) return false;
            auto id = PhotoExpression_get_Id->Invoke<Il2cppString*>(expression);
            if (!id || id->ToString().empty()) return false;

            auto maxCharacterAmount = PhotoExpression_GetMaxCharacterAmount->Invoke<int>(expression);
            if (maxCharacterAmount > 0 && characterCount > maxCharacterAmount) return false;

            auto impossibleCharacterIds = PhotoExpression_get_ImpossibleShootingCharacterIds->Invoke<void*>(expression);
            if (SolisStringListContainsAny(impossibleCharacterIds, characterIds)) return false;

            if (requireNoCostumeType && PhotoExpression_get_CostumeTypeIds && PhotoExpression_get_ForceCostumeTypeId) {
                auto costumeTypeIds = PhotoExpression_get_CostumeTypeIds->Invoke<void*>(expression);
                Il2cppUtils::Tools::CSListEditor<Il2cppString*> costumeTypeEditor(costumeTypeIds);
                auto forceCostumeTypeId = PhotoExpression_get_ForceCostumeTypeId->Invoke<Il2cppString*>(expression);
                if (costumeTypeEditor.get_Count() > 0) return false;
                if (forceCostumeTypeId && !forceCostumeTypeId->ToString().empty()) return false;
            }

            return true;
        };

        Il2cppUtils::Tools::CSListEditor<void*> expressionEditor(expressionList);
        if (!currentExpressionId.empty()) {
            for (auto expression : expressionEditor) {
                auto id = expression && PhotoExpression_get_Id ? PhotoExpression_get_Id->Invoke<Il2cppString*>(expression) : nullptr;
                if (id && id->ToString() == currentExpressionId && isExpressionSafe(expression, true)) {
                    return currentExpressionId;
                }
            }
        }

        for (auto expression : expressionEditor) {
            if (!isExpressionSafe(expression, true)) continue;
            auto id = PhotoExpression_get_Id->Invoke<Il2cppString*>(expression);
            return id->ToString();
        }

        for (auto expression : expressionEditor) {
            if (!isExpressionSafe(expression, false)) continue;
            auto id = PhotoExpression_get_Id->Invoke<Il2cppString*>(expression);
            return id->ToString();
        }

        return currentExpressionId;
    }

    bool GetSolisSafeIdsFromCostumeHairFields(void* costumeIds, void* hairIds,
                                              std::vector<std::string>& safeCostumeIds,
                                              std::vector<std::string>& safeHairIds) {
        if (!costumeIds && !hairIds) return false;

        static auto get_CharacterMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                 "MasterManager", "get_CharacterMaster");
        static auto get_CostumeMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                               "MasterManager", "get_CostumeMaster");
        static auto get_HairMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                            "MasterManager", "get_HairMaster");
        static auto CharacterMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                 "Solis.Common.Master",
                                                                                 "CharacterMaster", "GetAllWithSortByKey",
                                                                                 {"Solis.Common.Master.CharacterSortType"});
        static auto CostumeMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                               "Solis.Common.Master",
                                                                               "CostumeMaster", "GetAllWithSortByKey",
                                                                               {"Solis.Common.Master.CostumeSortType"});
        static auto HairMaster_GetAllWithSortByKey = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                            "Solis.Common.Master",
                                                                            "HairMaster", "GetAllWithSortByKey",
                                                                            {"Solis.Common.Master.HairSortType"});
        static auto Character_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                              "Character", "get_Id");
        static auto Character_get_DefaultLiveCostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                "Solis.Common.Proto.Master",
                                                                                "Character", "get_DefaultLiveCostumeId");
        static auto Costume_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                            "Costume", "get_Id");
        static auto Costume_get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                     "Costume", "get_CharacterId");
        static auto Costume_get_DefaultHairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                       "Solis.Common.Proto.Master",
                                                                       "Costume", "get_DefaultHairId");
        static auto Hair_get_Id = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                         "Hair", "get_Id");
        static auto Hair_get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                                                  "Hair", "get_CharacterId");
        if (!get_CharacterMaster || !get_CostumeMaster || !get_HairMaster || !CharacterMaster_GetAllWithSortByKey ||
            !CostumeMaster_GetAllWithSortByKey || !HairMaster_GetAllWithSortByKey || !Character_get_Id ||
            !Character_get_DefaultLiveCostumeId || !Costume_get_Id || !Costume_get_CharacterId ||
            !Costume_get_DefaultHairId || !Hair_get_Id || !Hair_get_CharacterId) {
            Log::Error("GetSolisSafeIdsFromCostumeHairFields failed: master methods missing");
            return false;
        }

        static std::unordered_map<std::string, std::string> defaultLiveCostumeByCharacter{};
        static std::unordered_map<std::string, std::string> defaultHairByCostume{};
        static std::unordered_map<std::string, std::string> characterByCostume{};
        static std::unordered_map<std::string, std::string> characterByHair{};

        auto characterMaster = get_CharacterMaster->Invoke<void*>(nullptr);
        auto costumeMaster = get_CostumeMaster->Invoke<void*>(nullptr);
        auto hairMaster = get_HairMaster->Invoke<void*>(nullptr);
        if (!characterMaster || !costumeMaster || !hairMaster) return false;

        if (defaultLiveCostumeByCharacter.empty()) {
            auto characterList = CharacterMaster_GetAllWithSortByKey->Invoke<void*>(characterMaster, 0x0);
            if (!characterList) return false;
            Il2cppUtils::Tools::CSListEditor<void*> editor(characterList);
            for (auto character : editor) {
                if (!character) continue;
                auto characterId = Character_get_Id->Invoke<Il2cppString*>(character);
                auto costumeId = Character_get_DefaultLiveCostumeId->Invoke<Il2cppString*>(character);
                if (!characterId || !costumeId) continue;
                auto characterIdStr = characterId->ToString();
                auto costumeIdStr = costumeId->ToString();
                if (!characterIdStr.empty() && !costumeIdStr.empty()) defaultLiveCostumeByCharacter[characterIdStr] = costumeIdStr;
            }
        }
        if (defaultHairByCostume.empty() || characterByCostume.empty()) {
            auto costumeList = CostumeMaster_GetAllWithSortByKey->Invoke<void*>(costumeMaster, 0x0);
            if (!costumeList) return false;
            Il2cppUtils::Tools::CSListEditor<void*> editor(costumeList);
            for (auto costume : editor) {
                if (!costume) continue;
                auto costumeId = Costume_get_Id->Invoke<Il2cppString*>(costume);
                auto characterId = Costume_get_CharacterId->Invoke<Il2cppString*>(costume);
                auto hairId = Costume_get_DefaultHairId->Invoke<Il2cppString*>(costume);
                if (!costumeId) continue;
                auto costumeIdStr = costumeId->ToString();
                if (characterId) {
                    auto characterIdStr = characterId->ToString();
                    if (!costumeIdStr.empty() && !characterIdStr.empty()) characterByCostume[costumeIdStr] = characterIdStr;
                }
                if (hairId) {
                    auto hairIdStr = hairId->ToString();
                    if (!costumeIdStr.empty() && !hairIdStr.empty()) defaultHairByCostume[costumeIdStr] = hairIdStr;
                }
            }
        }
        if (characterByHair.empty()) {
            auto hairList = HairMaster_GetAllWithSortByKey->Invoke<void*>(hairMaster, 0x0);
            if (!hairList) return false;
            Il2cppUtils::Tools::CSListEditor<void*> editor(hairList);
            for (auto hair : editor) {
                if (!hair) continue;
                auto hairId = Hair_get_Id->Invoke<Il2cppString*>(hair);
                auto characterId = Hair_get_CharacterId->Invoke<Il2cppString*>(hair);
                if (!hairId || !characterId) continue;
                auto hairIdStr = hairId->ToString();
                auto characterIdStr = characterId->ToString();
                if (!hairIdStr.empty() && !characterIdStr.empty()) characterByHair[hairIdStr] = characterIdStr;
            }
        }

        auto appendSafeForCharacter = [&](const std::string& characterId) {
            auto costumeIt = defaultLiveCostumeByCharacter.find(characterId);
            if (costumeIt == defaultLiveCostumeByCharacter.end()) return;
            auto hairIt = defaultHairByCostume.find(costumeIt->second);
            if (hairIt == defaultHairByCostume.end()) return;
            safeCostumeIds.emplace_back(costumeIt->second);
            safeHairIds.emplace_back(hairIt->second);
        };

        safeCostumeIds.clear();
        safeHairIds.clear();
        if (costumeIds) {
            Il2cppUtils::Tools::CSListEditor<Il2cppString*> costumeEditor(costumeIds);
            for (auto costumeId : costumeEditor) {
                if (!costumeId) continue;
                auto characterIt = characterByCostume.find(costumeId->ToString());
                if (characterIt != characterByCostume.end()) appendSafeForCharacter(characterIt->second);
            }
        }
        if (safeCostumeIds.empty() && hairIds) {
            Il2cppUtils::Tools::CSListEditor<Il2cppString*> hairEditor(hairIds);
            for (auto hairId : hairEditor) {
                if (!hairId) continue;
                auto characterIt = characterByHair.find(hairId->ToString());
                if (characterIt != characterByHair.end()) appendSafeForCharacter(characterIt->second);
            }
        }

        return !safeCostumeIds.empty() && safeCostumeIds.size() == safeHairIds.size();
    }

    bool ReplaceSolisCostumeHairRequestIds(void* costumeIds, void* hairIds) {
        std::vector<std::string> safeCostumeIds{};
        std::vector<std::string> safeHairIds{};
        if (!GetSolisSafeIdsFromCostumeHairFields(costumeIds, hairIds, safeCostumeIds, safeHairIds)) return false;

        safeCostumeIds = {safeCostumeIds[0]};
        safeHairIds = {safeHairIds[0]};

        auto replacedCostume = ForceReplaceSolisRepeatedStringField(costumeIds, safeCostumeIds);
        auto replacedHair = ForceReplaceSolisRepeatedStringField(hairIds, safeHairIds);
        Log::DebugFmt("ReplaceSolisCostumeHairRequestIds result: costume=%d hair=%d costumeCount=%d hairCount=%d",
                      replacedCostume, replacedHair, static_cast<int>(safeCostumeIds.size()),
                      static_cast<int>(safeHairIds.size()));
        return replacedCostume && replacedHair;
    }

    bool ReplaceSolisCostumeSetRequestIds(void* request,
                                          UnityResolve::Method* get_CostumeId,
                                          UnityResolve::Method* get_HairId,
                                          UnityResolve::Method* set_CostumeId,
                                          UnityResolve::Method* set_HairId) {
        if (!request || !get_CostumeId || !get_HairId || !set_CostumeId || !set_HairId) return false;

        auto costumeId = get_CostumeId->Invoke<Il2cppString*>(request);
        auto hairId = get_HairId->Invoke<Il2cppString*>(request);
        std::vector<std::string> requestedCostumeIds{costumeId ? costumeId->ToString() : ""};
        std::vector<std::string> requestedHairIds{hairId ? hairId->ToString() : ""};
        auto costumeIds = NewSolisStringList(requestedCostumeIds);
        auto hairIds = NewSolisStringList(requestedHairIds);

        std::vector<std::string> safeCostumeIds{};
        std::vector<std::string> safeHairIds{};
        if (!GetSolisSafeIdsFromCostumeHairFields(costumeIds, hairIds, safeCostumeIds, safeHairIds)) return false;
        if (safeCostumeIds.empty() || safeHairIds.empty()) return false;

        set_CostumeId->Invoke<void>(request, Il2cppString::New(safeCostumeIds[0]));
        set_HairId->Invoke<void>(request, Il2cppString::New(safeHairIds[0]));
        Log::DebugFmt("ReplaceSolisCostumeSetRequestIds: %s/%s -> %s/%s",
                      requestedCostumeIds[0].c_str(), requestedHairIds[0].c_str(),
                      safeCostumeIds[0].c_str(), safeHairIds[0].c_str());
        return true;
    }

    bool ReplaceSolisExpressionShootingRequestIds(void* request,
                                                  UnityResolve::Method* get_PhotoExpressionId,
                                                  UnityResolve::Method* set_PhotoExpressionId,
                                                  UnityResolve::Method* get_CharacterId,
                                                  UnityResolve::Method* set_CharacterId,
                                                  UnityResolve::Method* set_CostumeId,
                                                  UnityResolve::Method* set_HairId,
                                                  UnityResolve::Method* get_CharacterIds,
                                                  UnityResolve::Method* get_CostumeIds,
                                                  UnityResolve::Method* get_HairIds) {
        if (!request) return false;

        auto replacedSingle = false;
        auto replacedRepeated = false;
        void* characterIds = nullptr;
        if (get_CharacterIds && get_CostumeIds && get_HairIds) {
            characterIds = get_CharacterIds->Invoke<void*>(request);
            auto costumeIds = get_CostumeIds->Invoke<void*>(request);
            auto hairIds = get_HairIds->Invoke<void*>(request);
            replacedRepeated = ReplaceSolisCheckShootingRequestIds(characterIds, costumeIds, hairIds);
            if (replacedRepeated && set_CharacterId && set_CostumeId && set_HairId) {
                auto characterId = GetFirstSolisStringFromList(characterIds);
                auto costumeId = GetFirstSolisStringFromList(costumeIds);
                auto hairId = GetFirstSolisStringFromList(hairIds);
                if (characterId && costumeId && hairId) {
                    set_CharacterId->Invoke<void>(request, characterId);
                    set_CostumeId->Invoke<void>(request, costumeId);
                    set_HairId->Invoke<void>(request, hairId);
                    replacedSingle = true;
                }
            }
        }
        if (!replacedSingle && get_CharacterId && set_CostumeId && set_HairId) {
            replacedSingle = ReplaceSolisSingleShootingRequestIds(
                    request, get_CharacterId->Invoke<Il2cppString*>(request), set_CostumeId, set_HairId);
        }

        auto replacedExpression = false;
        if (get_PhotoExpressionId && set_PhotoExpressionId && characterIds) {
            auto currentExpressionId = get_PhotoExpressionId->Invoke<Il2cppString*>(request);
            auto safeExpressionId = GetSolisSafePhotoExpressionId(
                    characterIds, currentExpressionId ? currentExpressionId->ToString() : "");
            if (!safeExpressionId.empty() &&
                (!currentExpressionId || currentExpressionId->ToString() != safeExpressionId)) {
                set_PhotoExpressionId->Invoke<void>(request, Il2cppString::New(safeExpressionId));
                replacedExpression = true;
                Log::DebugFmt("ReplaceSolisExpressionShootingRequestIds expression: %s -> %s",
                              currentExpressionId ? currentExpressionId->ToString().c_str() : "",
                              safeExpressionId.c_str());
            }
        }

        Log::DebugFmt("ReplaceSolisExpressionShootingRequestIds result: single=%d repeated=%d expression=%d",
                      replacedSingle, replacedRepeated, replacedExpression);
        return replacedSingle || replacedRepeated || replacedExpression;
    }

    void* GetEmptySolisPhotoPoseTypes() {
        static void* emptyPoseTypes = nullptr;
        if (emptyPoseTypes) return emptyPoseTypes;

        static auto RepeatedField_PhotoPoseType_klass = Il2cppUtils::get_system_class_from_reflection_type_str(
            "Google.Protobuf.Collections.RepeatedField`1[Solis.Common.Proto.PhotoPoseType]");
        static auto RepeatedField_PhotoPoseType_ctor_mtd = RepeatedField_PhotoPoseType_klass ?
                Il2cppUtils::il2cpp_class_get_method_from_name(RepeatedField_PhotoPoseType_klass, ".ctor", 0) : nullptr;
        static auto RepeatedField_PhotoPoseType_ctor = RepeatedField_PhotoPoseType_ctor_mtd ?
                reinterpret_cast<void (*)(void*, void*)>(RepeatedField_PhotoPoseType_ctor_mtd->methodPointer) : nullptr;
        if (!RepeatedField_PhotoPoseType_klass || !RepeatedField_PhotoPoseType_ctor) {
            Log::Error("GetEmptySolisPhotoPoseTypes failed: RepeatedField<PhotoPoseType> missing");
            return nullptr;
        }

        emptyPoseTypes = UnityResolve::Invoke<void*>("il2cpp_object_new", RepeatedField_PhotoPoseType_klass);
        RepeatedField_PhotoPoseType_ctor(emptyPoseTypes, RepeatedField_PhotoPoseType_ctor_mtd);
        return emptyPoseTypes;
    }

    DEFINE_HOOK(void, LiveUtility_LoadLiveScene_FullSkip, (void* data, bool isFullSkip, void* method)) {
        if (Config::skipLiveToResult && data && LiveUtility_LoadLiveResult_Call) {
            Log::InfoFmt("LiveSkip: skip live scene and load result, isFullSkip=%d", isFullSkip ? 1 : 0);
            LiveUtility_LoadLiveResult_Call(data, nullptr);
            return;
        }
        return LiveUtility_LoadLiveScene_FullSkip_Orig(data, isFullSkip, method);
    }
    DEFINE_HOOK(void*, Solis_Photo_CheckShootingAsync, (int actionType, Il2cppString* photoActivityId,
        Il2cppString* photoMusicId, Il2cppString* photoStageId, void* characterIds, void* costumeIds,
        void* hairIds, void* ct, void* callOption, void* errorHandler, Il2cppString* requestIdForResponseCache,
        void* mtd)) {
        if (Config::unlockAllLive) {
            Log::DebugFmt("Photo.CheckShooting args: action=%d activity=%s music=%s stage=%s characters=%s costumes=%s hairs=%s",
                          actionType,
                          photoActivityId ? photoActivityId->ToString().c_str() : "",
                          photoMusicId ? photoMusicId->ToString().c_str() : "",
                          photoStageId ? photoStageId->ToString().c_str() : "",
                          SolisRepeatedStringFieldToLogString(characterIds).c_str(),
                          SolisRepeatedStringFieldToLogString(costumeIds).c_str(),
                          SolisRepeatedStringFieldToLogString(hairIds).c_str());
        }
        if (Config::unlockAllPhotoPose) {
            ReplaceSolisApiUnsafeShootingCharacterIds(characterIds);
        }
        if (Config::unlockAllLiveCostume) {
            void* safeCostumeIds = nullptr;
            void* safeHairIds = nullptr;
            if (TryGetSolisDefaultLiveIds(characterIds, &safeCostumeIds, &safeHairIds)) {
                costumeIds = safeCostumeIds;
                hairIds = safeHairIds;
            }
        }
        return Solis_Photo_CheckShootingAsync_Orig(actionType, photoActivityId, photoMusicId, photoStageId,
                                                   characterIds, costumeIds, hairIds, ct, callOption, errorHandler,
                                                   requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckShootingAsync_Request, (void* request, void* ct, void* callOption,
        void* errorHandler, Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllLive && request) {
            static auto get_ActionType = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_ActionType");
            static auto get_PhotoActivityId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCheckShootingRequest", "get_PhotoActivityId");
            static auto get_PhotoMusicId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_PhotoMusicId");
            static auto get_PhotoStageId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_PhotoStageId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckShootingRequest", "get_HairIds");
            auto activityId = get_PhotoActivityId ? get_PhotoActivityId->Invoke<Il2cppString*>(request) : nullptr;
            auto musicId = get_PhotoMusicId ? get_PhotoMusicId->Invoke<Il2cppString*>(request) : nullptr;
            auto stageId = get_PhotoStageId ? get_PhotoStageId->Invoke<Il2cppString*>(request) : nullptr;
            Log::DebugFmt("Photo.CheckShooting request: action=%d activity=%s music=%s stage=%s characters=%s costumes=%s hairs=%s",
                          get_ActionType ? get_ActionType->Invoke<int>(request) : -1,
                          activityId ? activityId->ToString().c_str() : "",
                          musicId ? musicId->ToString().c_str() : "",
                          stageId ? stageId->ToString().c_str() : "",
                          get_CharacterIds ? SolisRepeatedStringFieldToLogString(get_CharacterIds->Invoke<void*>(request)).c_str() : "",
                          get_CostumeIds ? SolisRepeatedStringFieldToLogString(get_CostumeIds->Invoke<void*>(request)).c_str() : "",
                          get_HairIds ? SolisRepeatedStringFieldToLogString(get_HairIds->Invoke<void*>(request)).c_str() : "");
            auto replacedCondition = ReplaceSolisPhotoCheckConditionIds(request);
            if (replacedCondition && get_ActionType && get_ActionType->Invoke<int>(request) != 3 &&
                get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CheckShootingAsync_Request_Orig(request, ct, callOption, errorHandler,
                                                           requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckSpecialShootingAsync, (int actionType, Il2cppString* specialPhotoShootingId,
        Il2cppString* musicId, Il2cppString* stageId, void* characterIds, void* costumeIds, void* hairIds,
        void* ct, void* callOption, void* errorHandler, Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose) {
            ReplaceSolisApiUnsafeShootingCharacterIds(characterIds);
        }
        if (Config::unlockAllLiveCostume) {
            void* safeCostumeIds = nullptr;
            void* safeHairIds = nullptr;
            if (TryGetSolisDefaultLiveIds(characterIds, &safeCostumeIds, &safeHairIds)) {
                costumeIds = safeCostumeIds;
                hairIds = safeHairIds;
            }
        }
        return Solis_Photo_CheckSpecialShootingAsync_Orig(actionType, specialPhotoShootingId, musicId, stageId,
                                                          characterIds, costumeIds, hairIds, ct, callOption,
                                                          errorHandler, requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckSpecialShootingAsync_Request, (void* request, void* ct, void* callOption,
        void* errorHandler, Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckSpecialShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckSpecialShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckSpecialShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckSpecialShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CheckSpecialShootingAsync_Request_Orig(request, ct, callOption, errorHandler,
                                                                  requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoContest_CheckShootingAsync, (Il2cppString* photoContestId, int actionType,
        Il2cppString* photoContestActivityId, Il2cppString* photoContestQuestMusicId,
        Il2cppString* photoContestQuestStageId, void* selectedCharacterIds, void* selectedCostumeIds,
        Il2cppString* sectionId, void* selectedHairIds, void* ct, void* callOption, void* errorHandler,
        Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose) {
            ReplaceSolisApiUnsafeShootingCharacterIds(selectedCharacterIds);
        }
        if (Config::unlockAllLiveCostume) {
            void* safeCostumeIds = nullptr;
            void* safeHairIds = nullptr;
            if (TryGetSolisDefaultLiveIds(selectedCharacterIds, &safeCostumeIds, &safeHairIds)) {
                selectedCostumeIds = safeCostumeIds;
                selectedHairIds = safeHairIds;
            }
        }
        return Solis_PhotoContest_CheckShootingAsync_Orig(photoContestId, actionType, photoContestActivityId,
                                                          photoContestQuestMusicId, photoContestQuestStageId,
                                                          selectedCharacterIds, selectedCostumeIds, sectionId,
                                                          selectedHairIds, ct, callOption, errorHandler,
                                                          requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoContest_CheckShootingAsync_Request, (void* request, void* ct, void* callOption,
        void* errorHandler, Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_SelectedCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestCheckShootingRequest", "get_SelectedCharacterIds");
            if (get_SelectedCharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_SelectedCharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_SelectedCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestCheckShootingRequest", "get_SelectedCharacterIds");
            static auto get_SelectedCostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                        "PhotoContestCheckShootingRequest", "get_SelectedCostumeIds");
            static auto get_SelectedHairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoContestCheckShootingRequest", "get_SelectedHairIds");
            if (get_SelectedCharacterIds && get_SelectedCostumeIds && get_SelectedHairIds) {
                ReplaceSolisCheckShootingRequestIds(get_SelectedCharacterIds->Invoke<void*>(request),
                                                    get_SelectedCostumeIds->Invoke<void*>(request),
                                                    get_SelectedHairIds->Invoke<void*>(request));
            }
        }
        return Solis_PhotoContest_CheckShootingAsync_Request_Orig(request, ct, callOption, errorHandler,
                                                                  requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoPanorama_CheckShootingAsync, (Il2cppString* photoMusicId, void* characterIds,
        void* costumeIds, void* hairIds, void* ct, void* callOption, void* errorHandler,
        Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose) {
            ReplaceSolisApiUnsafeShootingCharacterIds(characterIds);
        }
        if (Config::unlockAllLiveCostume) {
            void* safeCostumeIds = nullptr;
            void* safeHairIds = nullptr;
            if (TryGetSolisDefaultLiveIds(characterIds, &safeCostumeIds, &safeHairIds)) {
                costumeIds = safeCostumeIds;
                hairIds = safeHairIds;
            }
        }
        return Solis_PhotoPanorama_CheckShootingAsync_Orig(photoMusicId, characterIds, costumeIds, hairIds, ct,
                                                           callOption, errorHandler, requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoPanorama_CheckShootingAsync_Request, (void* request, void* ct, void* callOption,
        void* errorHandler, Il2cppString* requestIdForResponseCache, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCheckShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoPanoramaCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoPanoramaCheckShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_PhotoPanorama_CheckShootingAsync_Request_Orig(request, ct, callOption, errorHandler,
                                                                   requestIdForResponseCache, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllLive && request) {
            static auto get_ActionType = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_ActionType");
            static auto get_PhotoActivityId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCheckShootingRequest", "get_PhotoActivityId");
            static auto get_PhotoMusicId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_PhotoMusicId");
            static auto get_PhotoStageId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_PhotoStageId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckShootingRequest", "get_HairIds");
            auto activityId = get_PhotoActivityId ? get_PhotoActivityId->Invoke<Il2cppString*>(request) : nullptr;
            auto musicId = get_PhotoMusicId ? get_PhotoMusicId->Invoke<Il2cppString*>(request) : nullptr;
            auto stageId = get_PhotoStageId ? get_PhotoStageId->Invoke<Il2cppString*>(request) : nullptr;
            Log::DebugFmt("Photo.CheckShooting call: action=%d activity=%s music=%s stage=%s characters=%s costumes=%s hairs=%s",
                          get_ActionType ? get_ActionType->Invoke<int>(request) : -1,
                          activityId ? activityId->ToString().c_str() : "",
                          musicId ? musicId->ToString().c_str() : "",
                          stageId ? stageId->ToString().c_str() : "",
                          get_CharacterIds ? SolisRepeatedStringFieldToLogString(get_CharacterIds->Invoke<void*>(request)).c_str() : "",
                          get_CostumeIds ? SolisRepeatedStringFieldToLogString(get_CostumeIds->Invoke<void*>(request)).c_str() : "",
                          get_HairIds ? SolisRepeatedStringFieldToLogString(get_HairIds->Invoke<void*>(request)).c_str() : "");
            auto replacedCondition = ReplaceSolisPhotoCheckConditionIds(request);
            if (replacedCondition && get_ActionType && get_ActionType->Invoke<int>(request) != 3 &&
                get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CheckShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckSpecialShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckSpecialShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckSpecialShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckSpecialShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckSpecialShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CheckSpecialShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CheckExpressionShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCheckExpressionShootingRequest", "get_CharacterId");
            static auto set_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCheckExpressionShootingRequest", "set_CharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckExpressionShootingRequest", "get_CharacterIds");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_CharacterId, set_CharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_PhotoExpressionId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                       "PhotoCheckExpressionShootingRequest",
                                                                       "get_PhotoExpressionId");
            static auto set_PhotoExpressionId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                       "PhotoCheckExpressionShootingRequest",
                                                                       "set_PhotoExpressionId");
            static auto get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCheckExpressionShootingRequest", "get_CharacterId");
            static auto set_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCheckExpressionShootingRequest", "set_CharacterId");
            static auto set_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "PhotoCheckExpressionShootingRequest", "set_CostumeId");
            static auto set_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "PhotoCheckExpressionShootingRequest", "set_HairId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCheckExpressionShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCheckExpressionShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCheckExpressionShootingRequest", "get_HairIds");
            ReplaceSolisExpressionShootingRequestIds(request, get_PhotoExpressionId, set_PhotoExpressionId,
                                                     get_CharacterId, set_CharacterId,
                                                     set_CostumeId, set_HairId,
                                                     get_CharacterIds, get_CostumeIds, get_HairIds);
        }
        return Solis_Photo_CheckExpressionShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CreateShootingsAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateShootingsRequest", "get_MainCharacterId");
            static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateShootingsRequest", "set_MainCharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateShootingsRequest", "get_CharacterIds");
            static auto get_CreateShootingParams = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoCreateShootingsRequest",
                                                                          "get_CreateShootingParams");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_MainCharacterId, set_MainCharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
            if (get_CreateShootingParams) {
                ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(get_CreateShootingParams->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateShootingsRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCreateShootingsRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCreateShootingsRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CreateShootingsAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CreateSpecialShootingsAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateSpecialShootingsRequest", "get_MainCharacterId");
            static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateSpecialShootingsRequest", "set_MainCharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateSpecialShootingsRequest", "get_CharacterIds");
            static auto get_CreateShootingParams = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoCreateSpecialShootingsRequest",
                                                                          "get_CreateShootingParams");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_MainCharacterId, set_MainCharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
            if (get_CreateShootingParams) {
                ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(get_CreateShootingParams->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateSpecialShootingsRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCreateSpecialShootingsRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCreateSpecialShootingsRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Photo_CreateSpecialShootingsAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Photo_CreateExpressionShootingsAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateExpressionShootingsRequest", "get_MainCharacterId");
            static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoCreateExpressionShootingsRequest", "set_MainCharacterId");
            static auto get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateExpressionShootingsRequest", "get_CharacterId");
            static auto set_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateExpressionShootingsRequest", "set_CharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateExpressionShootingsRequest", "get_CharacterIds");
            static auto get_CreateShootingParams = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoCreateExpressionShootingsRequest",
                                                                          "get_CreateShootingParams");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_MainCharacterId, set_MainCharacterId);
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_CharacterId, set_CharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
            if (get_CreateShootingParams) {
                ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(get_CreateShootingParams->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_PhotoExpressionId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                       "PhotoCreateExpressionShootingsRequest",
                                                                       "get_PhotoExpressionId");
            static auto set_PhotoExpressionId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                       "PhotoCreateExpressionShootingsRequest",
                                                                       "set_PhotoExpressionId");
            static auto get_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateExpressionShootingsRequest", "get_CharacterId");
            static auto set_CharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                 "PhotoCreateExpressionShootingsRequest", "set_CharacterId");
            static auto set_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "PhotoCreateExpressionShootingsRequest", "set_CostumeId");
            static auto set_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "PhotoCreateExpressionShootingsRequest", "set_HairId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoCreateExpressionShootingsRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoCreateExpressionShootingsRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoCreateExpressionShootingsRequest", "get_HairIds");
            ReplaceSolisExpressionShootingRequestIds(request, get_PhotoExpressionId, set_PhotoExpressionId,
                                                     get_CharacterId, set_CharacterId,
                                                     set_CostumeId, set_HairId,
                                                     get_CharacterIds, get_CostumeIds, get_HairIds);
        }
        return Solis_Photo_CreateExpressionShootingsAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoContest_CheckShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_SelectedCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestCheckShootingRequest", "get_SelectedCharacterIds");
            if (get_SelectedCharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_SelectedCharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_SelectedCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestCheckShootingRequest", "get_SelectedCharacterIds");
            static auto get_SelectedCostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                        "PhotoContestCheckShootingRequest", "get_SelectedCostumeIds");
            static auto get_SelectedHairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoContestCheckShootingRequest", "get_SelectedHairIds");
            if (get_SelectedCharacterIds && get_SelectedCostumeIds && get_SelectedHairIds) {
                ReplaceSolisCheckShootingRequestIds(get_SelectedCharacterIds->Invoke<void*>(request),
                                                    get_SelectedCostumeIds->Invoke<void*>(request),
                                                    get_SelectedHairIds->Invoke<void*>(request));
            }
        }
        return Solis_PhotoContest_CheckShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoContest_SubmitShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoContestSubmitShootingRequest",
                                                                     "get_MainCharacterId");
            static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoContestSubmitShootingRequest",
                                                                     "set_MainCharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoContestSubmitShootingRequest",
                                                                  "get_CharacterIds");
            static auto get_SelectedCharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestSubmitShootingRequest",
                                                                          "get_SelectedCharacterIds");
            static auto get_CreateShootingParams = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoContestSubmitShootingRequest",
                                                                          "get_CreateShootingParams");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_MainCharacterId, set_MainCharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
            if (get_SelectedCharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_SelectedCharacterIds->Invoke<void*>(request));
            }
            if (get_CreateShootingParams) {
                ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(get_CreateShootingParams->Invoke<void*>(request));
            }
        }
        return Solis_PhotoContest_SubmitShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoPanorama_CheckShootingAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCheckShootingRequest", "get_CharacterIds");
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCheckShootingRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoPanoramaCheckShootingRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoPanoramaCheckShootingRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_PhotoPanorama_CheckShootingAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_PhotoPanorama_CreateShootingsAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllPhotoPose && request) {
            static auto get_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoPanoramaCreateShootingsRequest", "get_MainCharacterId");
            static auto set_MainCharacterId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                     "PhotoPanoramaCreateShootingsRequest", "set_MainCharacterId");
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCreateShootingsRequest", "get_CharacterIds");
            static auto get_CreateShootingParams = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                          "PhotoPanoramaCreateShootingsRequest",
                                                                          "get_CreateShootingParams");
            ReplaceSolisApiUnsafeShootingCharacterId(request, get_MainCharacterId, set_MainCharacterId);
            if (get_CharacterIds) {
                ReplaceSolisApiUnsafeShootingCharacterIds(get_CharacterIds->Invoke<void*>(request));
            }
            if (get_CreateShootingParams) {
                ReplaceSolisApiUnsafePhotoCreateShootingParamCharacterIds(get_CreateShootingParams->Invoke<void*>(request));
            }
        }
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CharacterIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                  "PhotoPanoramaCreateShootingsRequest", "get_CharacterIds");
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "PhotoPanoramaCreateShootingsRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "PhotoPanoramaCreateShootingsRequest", "get_HairIds");
            if (get_CharacterIds && get_CostumeIds && get_HairIds) {
                ReplaceSolisCheckShootingRequestIds(get_CharacterIds->Invoke<void*>(request),
                                                    get_CostumeIds->Invoke<void*>(request),
                                                    get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_PhotoPanorama_CreateShootingsAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Costume_SetCostumeAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "CostumeSetRequest", "get_CostumeId");
            static auto get_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "CostumeSetRequest", "get_HairId");
            static auto set_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "CostumeSetRequest", "set_CostumeId");
            static auto set_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "CostumeSetRequest", "set_HairId");
            ReplaceSolisCostumeSetRequestIds(request, get_CostumeId, get_HairId, set_CostumeId, set_HairId);
        }
        return Solis_Costume_SetCostumeAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Costume_SetLiveCostumeAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "CostumeLiveSetRequest", "get_CostumeId");
            static auto get_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "CostumeLiveSetRequest", "get_HairId");
            static auto set_CostumeId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                               "CostumeLiveSetRequest", "set_CostumeId");
            static auto set_HairId = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                            "CostumeLiveSetRequest", "set_HairId");
            ReplaceSolisCostumeSetRequestIds(request, get_CostumeId, get_HairId, set_CostumeId, set_HairId);
        }
        return Solis_Costume_SetLiveCostumeAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    DEFINE_HOOK(void*, Solis_Costume_CheckBulkAsync_Call, (void* self, void* request, void* metadata,
        void* deadline, void* ct, void* mtd)) {
        if (Config::unlockAllLiveCostume && request) {
            static auto get_CostumeIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                                "CostumeCheckBulkRequest", "get_CostumeIds");
            static auto get_HairIds = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                                             "CostumeCheckBulkRequest", "get_HairIds");
            if (get_CostumeIds && get_HairIds) {
                ReplaceSolisCostumeHairRequestIds(get_CostumeIds->Invoke<void*>(request),
                                                  get_HairIds->Invoke<void*>(request));
            }
        }
        return Solis_Costume_CheckBulkAsync_Call_Orig(self, request, metadata, deadline, ct, mtd);
    }

    SolisUniTask getSolisCompletedUniTask() {
        SolisUniTask ret{};
        static auto unitask_klass = Il2cppUtils::GetClass("UniTask.dll", "Cysharp.Threading.Tasks", "UniTask");
        static auto CompletedTask_field = unitask_klass ? unitask_klass->Get<UnityResolve::Field>("CompletedTask") : nullptr;
        if (!unitask_klass || !CompletedTask_field) return ret;

        UnityResolve::Invoke<void>("il2cpp_field_static_get_value", CompletedTask_field->address, &ret);
        return ret;
    }

    DEFINE_HOOK(SolisUniTask, Solis_CharacterCostumeScreenPresenter_CheckBulkAsync, (void* self, void* ct, void* mtd)) {
        if (Config::unlockAllLiveCostume) {
            return getSolisCompletedUniTask();
        }
        return Solis_CharacterCostumeScreenPresenter_CheckBulkAsync_Orig(self, ct, mtd);
    }

    DEFINE_HOOK(bool, Solis_Costume_get_IsUserUnavailable, (void* self, void* mtd)) {
        auto ret = Solis_Costume_get_IsUserUnavailable_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume || !self) return ret;
        return false;
    }

    DEFINE_HOOK(bool, Solis_Costume_get_IsDisableAdmin, (void* self, void* mtd)) {
        auto ret = Solis_Costume_get_IsDisableAdmin_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume || !self) return ret;
        return false;
    }

    DEFINE_HOOK(bool, Solis_Hair_get_IsDisableAdmin, (void* self, void* mtd)) {
        auto ret = Solis_Hair_get_IsDisableAdmin_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume || !self) return ret;
        return false;
    }

    DEFINE_HOOK(void*, Solis_Costume_get_ImpossiblePhotoPoseTypes, (void* self, void* mtd)) {
        auto ret = Solis_Costume_get_ImpossiblePhotoPoseTypes_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume) return ret;

        auto emptyPoseTypes = GetEmptySolisPhotoPoseTypes();
        return emptyPoseTypes ? emptyPoseTypes : ret;
    }

    DEFINE_HOOK(void*, Solis_Hair_get_ImpossiblePhotoPoseTypes, (void* self, void* mtd)) {
        auto ret = Solis_Hair_get_ImpossiblePhotoPoseTypes_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume) return ret;

        auto emptyPoseTypes = GetEmptySolisPhotoPoseTypes();
        return emptyPoseTypes ? emptyPoseTypes : ret;
    }

    DEFINE_HOOK(void*, Solis_ActorCostume_get_SdHair, (void* self, void* mtd)) {
        auto ret = Solis_ActorCostume_get_SdHair_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume || !self) return ret;
        return nullptr;
    }

    DEFINE_HOOK(void*, Solis_ActorCostume_GetCurrentIntersectedPoseTypes, (void* self, void* mtd)) {
        auto ret = Solis_ActorCostume_GetCurrentIntersectedPoseTypes_Orig(self, mtd);
        if (!Config::unlockAllLiveCostume || !self) return ret;

        static auto ActorCostume_get_Costume = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Data",
                                                                      "ActorCostume", "get_Costume");
        static auto Costume_GetPossiblePoseTypes = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                          "Solis.Common.Proto.Master",
                                                                          "Costume", "GetPossiblePoseTypes");
        if (!ActorCostume_get_Costume || !Costume_GetPossiblePoseTypes) return ret;

        auto costume = ActorCostume_get_Costume->Invoke<void*>(self);
        if (!costume) return ret;

        auto poseTypes = Costume_GetPossiblePoseTypes->Invoke<void*>(costume);
        return poseTypes ? poseTypes : ret;
    }

    DEFINE_HOOK(void*, Solis_ActorCostume_GetExpressionIntersectedPoseTypes,
        (void* self, void* expression, void* mtd)) {
        auto ret = Solis_ActorCostume_GetExpressionIntersectedPoseTypes_Orig(self, expression, mtd);
        if (!Config::unlockAllLiveCostume || !expression) return ret;

        static auto PhotoExpression_GetPossiblePoseTypes = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                  "Solis.Common.Proto.Master",
                                                                                  "PhotoExpression",
                                                                                  "GetPossiblePoseTypes");
        if (!PhotoExpression_GetPossiblePoseTypes) return ret;

        auto poseTypes = PhotoExpression_GetPossiblePoseTypes->Invoke<void*>(expression);
        return poseTypes ? poseTypes : ret;
    }

    DEFINE_HOOK(void*, Solis_UserCostumeCollection_FindBy, (void* self, void* predicate, void* mtd)) {
        auto ret = Solis_UserCostumeCollection_FindBy_Orig(self, predicate, mtd);
        if (!Config::unlockAllLiveCostume) return ret;

        auto this_klass = Il2cppUtils::get_class_from_instance(self);
        if (!this_klass || std::string(this_klass->name) != "UserCostumeCollection") return ret;

        static auto UserCostumeCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                        "UserCostumeCollection");
        static auto UserCostumeCollection_GetAllList_mtd = UserCostumeCollection_klass ?
                Il2cppUtils::il2cpp_class_get_method_from_name(UserCostumeCollection_klass->address, "GetAllList", 1) : nullptr;
        static auto UserCostumeCollection_GetAllList = UserCostumeCollection_GetAllList_mtd ?
                reinterpret_cast<void* (*)(void*, void*)>(UserCostumeCollection_GetAllList_mtd->methodPointer) : nullptr;
        if (!UserCostumeCollection_GetAllList) return ret;

        auto origList = UserCostumeCollection_GetAllList(self, nullptr);
        return AddSolisCostumesToUserCollection(origList);
    }

    DEFINE_HOOK(void*, Solis_UserCostumeCollection_GetAllList, (void* self, void* comparison, void* mtd)) {
        auto ret = Solis_UserCostumeCollection_GetAllList_Orig(self, comparison, mtd);

        auto this_klass = Il2cppUtils::get_class_from_instance(self);
        if (!this_klass) return ret;

        std::string thisKlassName(this_klass->name);
        if (Config::unlockAllLiveCostume) {
            if (thisKlassName == "UserCostumeCollection") return AddSolisCostumesToUserCollection(ret);
            if (thisKlassName == "UserHairCollection") return AddSolisHairsToUserCollection(ret);
        }
        if (Config::unlockAllLive && thisKlassName == "UserMusicCollection") {
            return AddSolisMusicsToUserCollection(ret);
        }
        if (Config::unlockAllPhotoPose && thisKlassName == "UserPhotoPoseCollection") {
            return AddSolisPhotoPosesToUserCollection(ret);
        }
        return ret;
    }

    DEFINE_HOOK(bool, Solis_UserCostumeCollection_Exists, (void* self, Il2cppString* costumeId, void* mtd)) {
        auto ret = Solis_UserCostumeCollection_Exists_Orig(self, costumeId, mtd);
        if (!costumeId) return ret;

        auto this_klass = Il2cppUtils::get_class_from_instance(self);
        if (!this_klass) return ret;

        auto idStr = costumeId->ToString();
        std::string thisKlassName(this_klass->name);
        if (Config::unlockAllLiveCostume) {
            if (thisKlassName == "UserCostumeCollection") return IsSolisMasterIdExists(idStr, SolisMasterIdType::CostumeId) || ret;
            if (thisKlassName == "UserHairCollection") return IsSolisMasterIdExists(idStr, SolisMasterIdType::HairId) || ret;
        }
        if (Config::unlockAllLive && thisKlassName == "UserMusicCollection") {
            return IsSolisMasterIdExists(idStr, SolisMasterIdType::MusicId) || ret;
        }
        if (Config::unlockAllPhotoPose && thisKlassName == "UserPhotoPoseCollection") {
            return IsSolisMasterIdExists(idStr, SolisMasterIdType::PhotoPoseId) || ret;
        }
        return ret;
    }

    DEFINE_HOOK(void*, Solis_UserCostumeCollection_GetSortedCharacterCostumes, (void* self, Il2cppString* characterId, void* mtd)) {
        auto ret = Solis_UserCostumeCollection_GetSortedCharacterCostumes_Orig(self, characterId, mtd);
        if (!Config::unlockAllLiveCostume || !characterId) return ret;
        return AddSolisCostumesToUserCollection(ret, characterId->ToString());
    }

    DEFINE_HOOK(void*, Solis_UserCostumeCollection_GetOrderSortedCharacterCostumes, (void* self, Il2cppString* characterId, void* mtd)) {
        auto ret = Solis_UserCostumeCollection_GetOrderSortedCharacterCostumes_Orig(self, characterId, mtd);
        if (!Config::unlockAllLiveCostume || !characterId) return ret;
        return AddSolisCostumesToUserCollection(ret, characterId->ToString());
    }

    DEFINE_HOOK(void*, Solis_UserHairCollection_GetAllList, (void* self, void* comparison, void* mtd)) {
        auto ret = Solis_UserHairCollection_GetAllList_Orig(self, comparison, mtd);
        if (!Config::unlockAllLiveCostume) return ret;

        auto this_klass = Il2cppUtils::get_class_from_instance(self);
        if (!this_klass || std::string(this_klass->name) != "UserHairCollection") return ret;
        return AddSolisHairsToUserCollection(ret);
    }

    DEFINE_HOOK(bool, Solis_UserHairCollection_Exists, (void* self, Il2cppString* hairId, void* mtd)) {
        auto ret = Solis_UserHairCollection_Exists_Orig(self, hairId, mtd);
        if (!Config::unlockAllLiveCostume || !hairId) return ret;
        return IsSolisMasterIdExists(hairId->ToString(), SolisMasterIdType::HairId) || ret;
    }

    DEFINE_HOOK(void*, Solis_UserHairCollection_GetSortedCharacterHairs,
        (void* self, Il2cppString* characterId, void* costume, bool isBaseHairOnly, void* mtd)) {
        auto ret = Solis_UserHairCollection_GetSortedCharacterHairs_Orig(self, characterId, costume, isBaseHairOnly, mtd);
        if (!Config::unlockAllLiveCostume || !characterId) return ret;
        return AddSolisHairsToUserCollection(ret, characterId->ToString());
    }

    DEFINE_HOOK(void*, Solis_UserHairCollection_GetSortedCharacterOrnamentHairs,
        (void* self, Il2cppString* hairId, void* mtd)) {
        auto ret = Solis_UserHairCollection_GetSortedCharacterOrnamentHairs_Orig(self, hairId, mtd);
        if (!Config::unlockAllLiveCostume) return ret;

        static auto UserHairCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                     "UserHairCollection");
        static auto UserHairCollection_GetAllList_mtd = UserHairCollection_klass ?
                Il2cppUtils::il2cpp_class_get_method_from_name(UserHairCollection_klass->address, "GetAllList", 1) : nullptr;
        static auto UserHairCollection_GetAllList = UserHairCollection_GetAllList_mtd ?
                reinterpret_cast<void* (*)(void*, void*)>(UserHairCollection_GetAllList_mtd->methodPointer) : nullptr;
        if (!UserHairCollection_GetAllList) return ret;

        auto origList = UserHairCollection_GetAllList(self, nullptr);
        return AddSolisHairsToUserCollection(origList);
    }

    DEFINE_HOOK(bool, Solis_UserHairCollection_ExistsCharacterOrnamentHair,
        (void* self, Il2cppString* characterId, void* mtd)) {
        auto ret = Solis_UserHairCollection_ExistsCharacterOrnamentHair_Orig(self, characterId, mtd);
        if (!Config::unlockAllLiveCostume || !characterId) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_CostumeSpecifierExtensions_IsAppropriateCostume,
        (void* costumeSpecifier, void* costume, void* mtd)) {
        auto ret = Solis_CostumeSpecifierExtensions_IsAppropriateCostume_Orig(costumeSpecifier, costume, mtd);
        if (!Config::unlockAllLiveCostume || !costume) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_Hair_IsWearableCostume, (void* self, void* costume, void* mtd)) {
        auto ret = Solis_Hair_IsWearableCostume_Orig(self, costume, mtd);
        if (!Config::unlockAllLiveCostume || !self || !costume) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_ActivityCharacterSelectCommonModel_IsAppropriateCostume,
        (void* self, void* costume, void* mtd)) {
        auto ret = Solis_ActivityCharacterSelectCommonModel_IsAppropriateCostume_Orig(self, costume, mtd);
        if (!Config::unlockAllLiveCostume || !costume) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_RefreshLevelSelectScreenModel_IsAppropriateCostume,
        (void* self, void* refreshLevel, void* costume, void* mtd)) {
        auto ret = Solis_RefreshLevelSelectScreenModel_IsAppropriateCostume_Orig(self, refreshLevel, costume, mtd);
        if (!Config::unlockAllLiveCostume || !costume) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_CostumeChangeSheetModel_IsWearableCostume,
        (void* self, void* hair, void* mtd)) {
        auto ret = Solis_CostumeChangeSheetModel_IsWearableCostume_Orig(self, hair, mtd);
        if (!Config::unlockAllLiveCostume || !hair) return ret;
        return true;
    }

    DEFINE_HOOK(void*, Solis_UserMusicCollection_GetAllList, (void* self, void* comparison, void* mtd)) {
        auto ret = Solis_UserMusicCollection_GetAllList_Orig(self, comparison, mtd);
        if (!Config::unlockAllLive) return ret;

        auto this_klass = Il2cppUtils::get_class_from_instance(self);
        if (!this_klass || std::string(this_klass->name) != "UserMusicCollection") return ret;
        return AddSolisMusicsToUserCollection(ret);
    }

    DEFINE_HOOK(bool, Solis_UserMusicCollection_Exists, (void* self, Il2cppString* musicId, void* mtd)) {
        auto ret = Solis_UserMusicCollection_Exists_Orig(self, musicId, mtd);
        if (!Config::unlockAllLive || !musicId) return ret;
        return IsSolisMasterIdExists(musicId->ToString(), SolisMasterIdType::MusicId) || ret;
    }

    DEFINE_HOOK(bool, Solis_UserCharacterMusicCollection_Exists, (void* self, Il2cppString* characterId, Il2cppString* musicId, void* mtd)) {
        auto ret = Solis_UserCharacterMusicCollection_Exists_Orig(self, characterId, musicId, mtd);
        if (!Config::unlockAllLive || !musicId) return ret;
        return IsSolisMasterIdExists(musicId->ToString(), SolisMasterIdType::MusicId) || ret;
    }

    DEFINE_HOOK(void*, Solis_UserPhotoPoseCollection_GetUserPhotoPoses,
        (void* self, Il2cppString* characterId, bool checkReleased, void* mtd)) {
        auto ret = Solis_UserPhotoPoseCollection_GetUserPhotoPoses_Orig(self, characterId, checkReleased, mtd);
        if (!Config::unlockAllPhotoPose || !characterId) return ret;

        static auto get_PhotoPoseMotionMaster = Il2cppUtils::GetMethod("Assembly-CSharp.dll", "Solis.Common.Master",
                                                                       "MasterManager", "get_PhotoPoseMotionMaster");
        static auto PhotoPoseMotionMaster_GetCharacterPoses = Il2cppUtils::GetMethod("Assembly-CSharp.dll",
                                                                                     "Solis.Common.Master",
                                                                                     "PhotoPoseMotionMaster",
                                                                                     "GetCharacterPoses",
                                                                                     {"System.String", "System.Boolean"});
        if (!get_PhotoPoseMotionMaster || !PhotoPoseMotionMaster_GetCharacterPoses) return ret;

        auto master = get_PhotoPoseMotionMaster->Invoke<void*>(nullptr);
        if (!master) return ret;

        auto allPoses = PhotoPoseMotionMaster_GetCharacterPoses->Invoke<void*>(master, characterId, false);
        return allPoses ? allPoses : ret;
    }

    DEFINE_HOOK(bool, Solis_PhotoPose_IsReleased, (void* self, void* mtd)) {
        auto ret = Solis_PhotoPose_IsReleased_Orig(self, mtd);
        if (!Config::unlockAllPhotoPose) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoMusic_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoMusic_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoPanoramaMusic_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoPanoramaMusic_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoContestQuestMusic_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoContestQuestMusic_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_SpecialPhotoQuestMusicInfo_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_SpecialPhotoQuestMusicInfo_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoActivity_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoActivity_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoContestActivity_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoContestActivity_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_SpecialPhotoActivityInfo_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_SpecialPhotoActivityInfo_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoStage_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoStage_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoContestQuestStage_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoContestQuestStage_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_SpecialPhotoQuestStage_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_SpecialPhotoQuestStage_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoContestSectionInfo_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoContestSectionInfo_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_PhotoExpression_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_PhotoExpression_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_SpecialPhotoShootingInfo_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_SpecialPhotoShootingInfo_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_ActivityPhotographyGridListItemModel_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_ActivityPhotographyGridListItemModel_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_ExpressionPhotographyGridListItemModel_get_IsUnlocked, (void* self, void* mtd)) {
        auto ret = Solis_ExpressionPhotographyGridListItemModel_get_IsUnlocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(bool, Solis_LivePhotographyMusicListItemModel_get_IsUnLocked, (void* self, void* mtd)) {
        auto ret = Solis_LivePhotographyMusicListItemModel_get_IsUnLocked_Orig(self, mtd);
        if (!Config::unlockAllLive) return ret;
        return true;
    }

    DEFINE_HOOK(void, Solis_LivePhotographyMusicListItemModel_set_IsUnLocked, (void* self, bool value, void* mtd)) {
        if (Config::unlockAllLive) value = true;
        return Solis_LivePhotographyMusicListItemModel_set_IsUnLocked_Orig(self, value, mtd);
    }

    bool needRestoreHides = false;

    DEFINE_HOOK(bool, VLDOF_IsActive, (void* self)) {
        if (Config::enableFreeCamera) return false;
        return VLDOF_IsActive_Orig(self);
    }

    DEFINE_HOOK(void, SolisQualityManager_set_TargetFrameRate, (void* self, float value)) {
        const auto configFps = Config::targetFrameRate;
        SolisQualityManager_set_TargetFrameRate_Orig(self, configFps == 0 ? value : (float)configFps);
    }

    struct GraphicQualityState {
        void* manager = nullptr;
        int gameQuality = 0;
        int appliedOverride = -1;
        bool renderOverride = false;
        float renderScale = 0.0f;
        int maxBufferPixel = 0;
    };

    GraphicQualityState graphicQualityState;
    bool graphicQualityHooksReady = false;

    UnityResolve::Field* GetGraphicQualityField(const char* name) {
        static auto qualityClass = Il2cppUtils::GetClass("solis-submodule.Runtime.dll", "Solis.Common", "SolisQualityManager");
        return qualityClass ? qualityClass->Get<UnityResolve::Field>(name) : nullptr;
    }

    int GetUnityQualityCount() {
        static const int count = [] {
            auto getNames = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "QualitySettings", "get_names");
            if (!getNames) return 0;
            auto names = getNames->Invoke<UnityResolve::UnityType::Array<Il2cppString*>*>();
            return names ? static_cast<int>(names->max_length) : 0;
        }();
        return count;
    }

    void TrackGraphicQualityManager(void* self) {
        if (graphicQualityState.manager == self) return;
        static auto threeD = GetGraphicQualityField("<ThreeD>k__BackingField");
        graphicQualityState = {self, threeD ? Il2cppUtils::ClassGetFieldValue<int>(self, threeD) : 0, -1};
    }

    int GetRequestedGraphicQuality() {
        if (!graphicQualityHooksReady || !Config::useCustomeGraphicSettings) return 0;
        const int quality = NormalizeGraphicQuality(Config::graphicQuality);
        if (quality == 100 && GetUnityQualityCount() == 0) return 0;
        return quality;
    }

    DEFINE_HOOK(void, SolisQualityManager_SetQuality, (void* self, int level, void* method)) {
        TrackGraphicQualityManager(self);
        graphicQualityState.gameQuality = level;
        const int requested = GetRequestedGraphicQuality();
        const int effective = IsGameGraphicQuality(level) && requested != 0 ? requested : level;
        static auto threeD = GetGraphicQualityField("<ThreeD>k__BackingField");
        const bool overrideChanged = requested != 0 || graphicQualityState.appliedOverride > 0;
        if (threeD && overrideChanged && IsGameGraphicQuality(level)) {
            Il2cppUtils::ClassSetFieldValue(self, threeD, 0);
        }
        SolisQualityManager_SetQuality_Orig(self, effective, method);
        if (threeD && overrideChanged) Il2cppUtils::ClassSetFieldValue(self, threeD, level);
        graphicQualityState.appliedOverride = requested;
    }

    DEFINE_HOOK(void, SolisQualityManager_ApplySetting, (void* self, void* method)) {
        if (Config::targetFrameRate != 0) {
            SolisQualityManager_set_TargetFrameRate_Orig(self, Config::targetFrameRate);
        }
        static auto unityLevel = GetGraphicQualityField("QualitySettingsLevel");
        if (unityLevel && GetRequestedGraphicQuality() == 100) {
            const int level = Il2cppUtils::ClassGetFieldValue<int>(self, unityLevel);
            Il2cppUtils::ClassSetFieldValue(self, unityLevel, ClampUnityQuality(level, GetUnityQualityCount()));
        }
        SolisQualityManager_ApplySetting_Orig(self, method);
        if (Config::dbgMode && graphicQualityHooksReady) {
            static auto maxPixels = GetGraphicQualityField("MaxBufferPixel");
            Log::DebugFmt("GraphicQuality: requested=%d game=%d unity=%d max=%d resolutionOverride=%d",
                          GetRequestedGraphicQuality(), graphicQualityState.gameQuality,
                          unityLevel ? Il2cppUtils::ClassGetFieldValue<int>(self, unityLevel) : -1,
                          maxPixels ? Il2cppUtils::ClassGetFieldValue<int>(self, maxPixels) : -1,
                          Config::useCustomeGraphicSettings);
        }
    }

    // Issue #14: chat-history card titles ("Call History" / "Past interactions") are
    // clipped by TMP with an ellipsis when they are longer than the card. Wrap each
    // TalkHistoryBar._title in a RectTransform + RectMask2D and scroll it horizontally
    // while the current title overflows.
    namespace TitleMarquee {
        struct Entry { uint32_t handle; float overflow; float startTime; float lastX; };
        std::vector<Entry> entries;   // Unity main thread only
        int lastFrame = -1;
        constexpr const char* kMaskName = "HoshimiMarqueeMask";
        constexpr float kHoldSeconds = 1.5f;     // pause at start and at end
        constexpr float kSpeed = 80.0f;          // canvas units per second
        constexpr size_t kMaxEntries = 64;
    }

    // Called right after the game assigned new data to a TalkHistoryBar card. Re-runs on
    // every recycled card, so all layout work is guarded by the wrapper already existing.
    void SetupTalkHistoryTitleMarquee(void* bar) {
        if (!bar) return;
        void* title = SavedLogin::ReadObjectField(bar, "_title");
        if (!title || !IsNativeObjectAlive(title)) return;
        const auto titleKlass = Il2cppUtils::get_class_from_instance(title);
        if (!titleKlass || !titleKlass->name) return;
        if (strcmp(titleKlass->name, "SolisText") != 0 &&
            strcmp(titleKlass->name, "TextMeshProUGUI") != 0) return;

        static auto Component_get_transform = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto Transform_get_parent = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "get_parent");
        static auto get_anchorMin = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchorMin");
        static auto get_anchorMax = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchorMax");
        static auto get_pivot = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_pivot");
        static auto get_anchoredPosition = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_anchoredPosition");
        static auto get_sizeDelta = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_sizeDelta");
        static auto get_rect = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "get_rect");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        if (!Component_get_transform || !Transform_get_parent || !get_anchorMin || !get_anchorMax ||
            !get_pivot || !get_anchoredPosition || !get_sizeDelta || !get_rect || !set_anchoredPosition) return;

        void* titleTr = Component_get_transform->Invoke<void*>(title);
        if (!titleTr) return;
        void* parentTr = Transform_get_parent->Invoke<void*>(titleTr);
        if (!parentTr) return;
        const std::string parentName = GetObjectName(parentTr);
        // GetObjectName returns "" on failure, which must not be read as "not wrapped".
        if (parentName.empty()) return;

        if (parentName != TitleMarquee::kMaskName) {
            // First time this title is seen: the wrapper does not exist yet.
            const auto anchorMin = get_anchorMin->Invoke<UnityResolve::UnityType::Vector2>(titleTr);
            const auto anchorMax = get_anchorMax->Invoke<UnityResolve::UnityType::Vector2>(titleTr);
            const auto pivot = get_pivot->Invoke<UnityResolve::UnityType::Vector2>(titleTr);
            const auto anchoredPosition = get_anchoredPosition->Invoke<UnityResolve::UnityType::Vector2>(titleTr);
            const auto sizeDelta = get_sizeDelta->Invoke<UnityResolve::UnityType::Vector2>(titleTr);
            const auto rect = get_rect->Invoke<UnityResolve::UnityType::Rect>(titleTr);

            // Must be read before the title is reparented.
            static auto Transform_GetSiblingIndex = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "GetSiblingIndex");
            const int siblingIndex = Transform_GetSiblingIndex ? Transform_GetSiblingIndex->Invoke<int>(titleTr) : -1;

            void* go = CreateGameObject(TitleMarquee::kMaskName);
            if (!go) return;
            void* mask = AddComponentByType(go, "UnityEngine.UI.dll", "UnityEngine.UI", "RectMask2D");
            if (!mask) return;
            // RectMask2D's [RequireComponent(typeof(RectTransform))] creates the RectTransform; adding it directly crashes.
            void* wrapperTr = GetGameObjectTransform(go);
            if (!wrapperTr) return;

            // Keep the card's layer so the mask is rendered by the same camera.
            static auto Component_get_gameObject = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
            static auto GameObject_get_layer = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_layer");
            static auto GameObject_set_layer = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "set_layer", {"System.Int32"});
            if (Component_get_gameObject && GameObject_get_layer && GameObject_set_layer) {
                void* titleGo = Component_get_gameObject->Invoke<void*>(title);
                if (titleGo) {
                    const int layer = GameObject_get_layer->Invoke<int>(titleGo);
                    GameObject_set_layer->Invoke<void>(go, layer);
                }
            }

            static auto Transform_SetParent = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "SetParent",
                    {"UnityEngine.Transform", "System.Boolean"});
            static auto Transform_SetSiblingIndex = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "SetSiblingIndex", {"System.Int32"});
            static auto Transform_set_localScale = Il2cppUtils::GetMethod(
                    "UnityEngine.CoreModule.dll", "UnityEngine", "Transform", "set_localScale", {"UnityEngine.Vector3"});
            if (!Transform_SetParent || !Transform_SetSiblingIndex || !Transform_set_localScale) return;

            Transform_SetParent->Invoke<void>(wrapperTr, parentTr, false);
            if (siblingIndex >= 0) Transform_SetSiblingIndex->Invoke<void>(wrapperTr, siblingIndex);

            // Pad the mask 40 units vertically so RectMask2D does not clip 48pt descenders.
            SetRectTransform(wrapperTr, anchorMin, anchorMax, pivot, anchoredPosition,
                             UnityResolve::UnityType::Vector2(sizeDelta.x, sizeDelta.y + 40.0f));
            Transform_set_localScale->Invoke<void>(wrapperTr, UnityResolve::UnityType::Vector3(1.0f, 1.0f, 1.0f));

            if (mask) {
                struct MarqueeVec2Int { int32_t x; int32_t y; };
                static auto RectMask2D_set_softness = Il2cppUtils::GetMethod(
                        "UnityEngine.UI.dll", "UnityEngine.UI", "RectMask2D", "set_softness", {"UnityEngine.Vector2Int"});
                if (RectMask2D_set_softness) RectMask2D_set_softness->Invoke<void>(mask, MarqueeVec2Int{12, 0});
            }

            Transform_SetParent->Invoke<void>(titleTr, wrapperTr, false);
            SetRectTransform(titleTr,
                             UnityResolve::UnityType::Vector2(0.0f, 0.5f),
                             UnityResolve::UnityType::Vector2(0.0f, 0.5f),
                             UnityResolve::UnityType::Vector2(0.0f, 0.5f),
                             UnityResolve::UnityType::Vector2(0.0f, 0.0f),
                             UnityResolve::UnityType::Vector2(rect.fWidth, rect.fHeight));

            static int wrapLogCount = 0;
            if (wrapLogCount < 3) {
                ++wrapLogCount;
                Log::InfoFmt("[TitleMarquee] wrapped path=%s w=%.1f",
                             GetUnityComponentPath(title).c_str(), rect.fWidth);
            }
        }

        // Call History cards have no date label, so the title can use that free space:
        // widen the mask when the right-side date is missing. Cards are recycled between
        // modals, so this must run on every call, not only when the wrapper was created.
        static auto Component_get_gameObject = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_gameObject");
        static auto GameObject_get_activeSelf = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "GameObject", "get_activeSelf");
        static auto TMP_get_text = Il2cppUtils::GetMethod(
                "Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_text");
        static auto set_sizeDelta = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_sizeDelta", {"UnityEngine.Vector2"});

        void* wrapperTr = Transform_get_parent->Invoke<void*>(titleTr);
        if (!wrapperTr) return;
        void* wrapperParentTr = Transform_get_parent->Invoke<void*>(wrapperTr);
        if (!wrapperParentTr) return;

        // An unresolvable lookup must not shrink the title: keep the original width then.
        bool dateVisible = true;
        if (Component_get_gameObject && GameObject_get_activeSelf && TMP_get_text) {
            void* dateText = SavedLogin::ReadObjectField(bar, "_arrivedTime");
            if (!dateText || !IsNativeObjectAlive(dateText)) {
                dateVisible = false;
            } else {
                void* dateGo = Component_get_gameObject->Invoke<void*>(dateText);
                dateVisible = dateGo && GameObject_get_activeSelf->Invoke<bool>(dateGo);
                if (dateVisible) {
                    auto* dateStr = TMP_get_text->Invoke<Il2cppString*>(dateText);
                    const std::string dateTextStr = dateStr ? dateStr->ToString() : std::string();
                    dateVisible = dateTextStr.find_first_not_of(' ') != std::string::npos;
                }
            }
        }

        const float baseWidth = get_sizeDelta->Invoke<UnityResolve::UnityType::Vector2>(titleTr).x;
        const float parentWidth = get_rect->Invoke<UnityResolve::UnityType::Rect>(wrapperParentTr).fWidth;
        const auto wrapperPos = get_anchoredPosition->Invoke<UnityResolve::UnityType::Vector2>(wrapperTr);
        const auto wrapperSize = get_sizeDelta->Invoke<UnityResolve::UnityType::Vector2>(wrapperTr);

        float targetWidth = baseWidth;
        if (!dateVisible) targetWidth = std::max(baseWidth, parentWidth - 2.0f * wrapperPos.x);

        if (set_sizeDelta && std::fabs(targetWidth - wrapperSize.x) > 0.5f) {
            set_sizeDelta->Invoke<void>(wrapperTr,
                                        UnityResolve::UnityType::Vector2(targetWidth, wrapperSize.y));
        }

        static int widthLogCount = 0;
        if (widthLogCount < 6) {
            ++widthLogCount;
            Log::InfoFmt("[TitleMarquee] date visible=%d width=%.1f parent=%.1f base=%.1f",
                         dateVisible ? 1 : 0, targetWidth, parentWidth, baseWidth);
        }

        // Let the text render past the card bounds so it can be scrolled inside the mask.
        static auto TMP_set_overflowMode = Il2cppUtils::GetMethod(
                "Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "set_overflowMode", {"TMPro.TextOverflowModes"});
        static auto TMP_get_preferredWidth = Il2cppUtils::GetMethod(
                "Unity.TextMeshPro.dll", "TMPro", "TMP_Text", "get_preferredWidth");
        if (!TMP_set_overflowMode || !TMP_get_preferredWidth) return;
        TMP_set_overflowMode->Invoke<void>(title, 0);
        const float preferred = TMP_get_preferredWidth->Invoke<float>(title);

        // The title's parent is now the wrapper, so its rect is the visible width.
        const float width = get_rect->Invoke<UnityResolve::UnityType::Rect>(wrapperTr).fWidth;
        const float overflow = preferred - width;

        set_anchoredPosition->Invoke<void>(titleTr, UnityResolve::UnityType::Vector2(0.0f, 0.0f));

        // Registry: purge dead entries, then update/add this title.
        int found = -1;
        for (size_t i = 0; i < TitleMarquee::entries.size();) {
            void* target = TitleMarquee::entries[i].handle
                    ? UnityResolve::Invoke<void*, uint32_t>("il2cpp_gchandle_get_target", TitleMarquee::entries[i].handle)
                    : nullptr;
            if (!target || !IsNativeObjectAlive(target)) {
                if (TitleMarquee::entries[i].handle) {
                    UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", TitleMarquee::entries[i].handle);
                }
                TitleMarquee::entries.erase(TitleMarquee::entries.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (target == title && found < 0) found = static_cast<int>(i);
            ++i;
        }

        if (overflow > 2.0f) {
            const float now = GetRealtimeSinceStartup();
            if (found >= 0) {
                TitleMarquee::entries[found].overflow = overflow;
                TitleMarquee::entries[found].startTime = now;
                TitleMarquee::entries[found].lastX = 0.0f;
            } else if (TitleMarquee::entries.size() < TitleMarquee::kMaxEntries) {
                const auto handle = UnityResolve::Invoke<uint32_t, void*, bool>(
                        "il2cpp_gchandle_new_weakref", title, false);
                if (handle) {
                    TitleMarquee::entries.push_back(TitleMarquee::Entry{handle, overflow, now, 0.0f});
                }
            }
        } else if (found >= 0) {
            if (TitleMarquee::entries[found].handle) {
                UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", TitleMarquee::entries[found].handle);
            }
            TitleMarquee::entries.erase(TitleMarquee::entries.begin() + static_cast<std::ptrdiff_t>(found));
        }
    }

    // Per-frame tick: keep overflowing titles scrolling left, held at both ends.
    void UpdateTalkHistoryTitleMarquees() {
        if (TitleMarquee::entries.empty()) return;

        static auto Time_get_frameCount = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Time", "get_frameCount");
        if (!Time_get_frameCount) return;
        const int frame = Time_get_frameCount->Invoke<int>();
        if (frame == TitleMarquee::lastFrame) return;
        TitleMarquee::lastFrame = frame;

        static auto Component_get_transform = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "Component", "get_transform");
        static auto set_anchoredPosition = Il2cppUtils::GetMethod(
                "UnityEngine.CoreModule.dll", "UnityEngine", "RectTransform", "set_anchoredPosition", {"UnityEngine.Vector2"});
        if (!Component_get_transform || !set_anchoredPosition) return;

        const float now = GetRealtimeSinceStartup();
        for (size_t i = 0; i < TitleMarquee::entries.size();) {
            auto& entry = TitleMarquee::entries[i];
            void* target = entry.handle
                    ? UnityResolve::Invoke<void*, uint32_t>("il2cpp_gchandle_get_target", entry.handle)
                    : nullptr;
            if (!target || !IsNativeObjectAlive(target)) {
                if (entry.handle) UnityResolve::Invoke<void, uint32_t>("il2cpp_gchandle_free", entry.handle);
                TitleMarquee::entries.erase(TitleMarquee::entries.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }

            const float scroll = entry.overflow / TitleMarquee::kSpeed;
            const float cycle = TitleMarquee::kHoldSeconds + scroll + TitleMarquee::kHoldSeconds;
            const float t = std::fmod(now - entry.startTime, cycle);
            float x;
            if (t < TitleMarquee::kHoldSeconds) {
                x = 0.0f;
            } else if (t < TitleMarquee::kHoldSeconds + scroll) {
                x = -entry.overflow * ((t - TitleMarquee::kHoldSeconds) / scroll);
            } else {
                x = -entry.overflow;
            }

            if (std::fabs(x - entry.lastX) > 0.05f) {
                void* tr = Component_get_transform->Invoke<void*>(target);
                if (tr) {
                    set_anchoredPosition->Invoke<void>(tr, UnityResolve::UnityType::Vector2(x, 0.0f));
                    entry.lastX = x;
                }
            }
            ++i;
        }
    }

    DEFINE_HOOK(void, TalkHistoryBar_SetTalkHistoryData, (void* self, void* message, void* method)) {
        TalkHistoryBar_SetTalkHistoryData_Orig(self, message, method);
        SetupTalkHistoryTitleMarquee(self);
    }

    DEFINE_HOOK(void, TalkHistoryBar_SetTelephoneHistoryData, (void* self, void* telephone, void* method)) {
        TalkHistoryBar_SetTelephoneHistoryData_Orig(self, telephone, method);
        SetupTalkHistoryTitleMarquee(self);
    }

    DEFINE_HOOK(void, SolisQualityManager_Update, (void* self, void* method)) {
        TrackGraphicQualityManager(self);
        const int requested = GetRequestedGraphicQuality();
        const bool renderOverride = Config::useCustomeGraphicSettings;
        const float renderScale = std::isfinite(Config::renderScale) ? std::clamp(Config::renderScale, 0.25f, 2.0f) : 1.0f;
        const int maxPixels = std::clamp(Config::maxBufferPixel, 256, 4096) & ~1;
        const bool resolutionChanged = renderOverride != graphicQualityState.renderOverride ||
                (renderOverride && (renderScale != graphicQualityState.renderScale || maxPixels != graphicQualityState.maxBufferPixel));
        if (graphicQualityHooksReady && (requested != graphicQualityState.appliedOverride || resolutionChanged) &&
                IsGameGraphicQuality(graphicQualityState.gameQuality)) {
            const int effective = requested != 0 ? requested : graphicQualityState.gameQuality;
            static auto threeD = GetGraphicQualityField("<ThreeD>k__BackingField");
            Il2cppUtils::ClassSetFieldValue(self, threeD, 0);
            SolisQualityManager_SetQuality_Orig(self, effective, nullptr);
            Il2cppUtils::ClassSetFieldValue(self, threeD, graphicQualityState.gameQuality);
            graphicQualityState.appliedOverride = requested;
            graphicQualityState.renderOverride = renderOverride;
            graphicQualityState.renderScale = renderScale;
            graphicQualityState.maxBufferPixel = maxPixels;
        }
        SolisQualityManager_Update_Orig(self, method);
    }

    DEFINE_HOOK(void, SolisQualityManager_OnInitialize, (void* self, void* method)) {
        graphicQualityState = {};
        SolisQualityManager_OnInitialize_Orig(self, method);
    }

    DEFINE_HOOK(void, UIManager_UpdateRenderTarget, (UnityResolve::UnityType::Vector2 ratio, void* mtd)) {
        // const auto resolution = GetResolution();
        // Log::DebugFmt("UIManager_UpdateRenderTarget: %f, %f", ratio.x, ratio.y);
        return UIManager_UpdateRenderTarget_Orig(ratio, mtd);
    }

    thread_local void* renderResolutionCamera = nullptr;

    int GetRequestedAntiAliasing() {
        const int mode = Config::antiAliasingMode;
        return Config::useCustomeGraphicSettings && mode >= 0 && mode <= 2 ? mode : -1;
    }

    void* GetMainGraphicCamera() {
        static auto getController = Il2cppUtils::GetMethod("vl-unity.Runtime.dll", "VL", "VLCameraController", "get_Instance");
        static auto controllerClass = Il2cppUtils::GetClass("vl-unity.Runtime.dll", "VL.Rendering", "VLSRPCameraController");
        static auto getCamera = Il2cppUtils::GetMethod("vl-unity.Runtime.dll", "VL.Rendering", "VLSRPCameraController", "get_mainCamera");
        if (!getController || !controllerClass || !getCamera) return nullptr;
        auto controller = getController->Invoke<void*>();
        if (!controller) return nullptr;
        auto actualClass = UnityResolve::Invoke<void*>("il2cpp_object_get_class", controller);
        if (!UnityResolve::Invoke<bool>("il2cpp_class_is_assignable_from", controllerClass->address, actualClass)) return nullptr;
        return getCamera->Invoke<void*>(controller);
    }

    int GetUnboxedGraphicsFieldOffset(const char* className, const char* fieldName) {
        auto klass = Il2cppUtils::GetClass("Unity.RenderPipelines.Universal.Runtime.dll", "UnityEngine.Rendering.Universal", className);
        auto field = klass ? klass->Get<UnityResolve::Field>(fieldName) : nullptr;
        if (!field) return -1;
        uint32_t alignment = 0;
        const int size = UnityResolve::Invoke<int>("il2cpp_class_value_size", klass->address, &alignment);
        const int offset = static_cast<int>(field->offset) - static_cast<int>(sizeof(void*) * 2);
        return offset >= 0 && size >= static_cast<int>(sizeof(void*)) && offset <= size - static_cast<int>(sizeof(void*)) ? offset : -1;
    }

    struct GraphicsCameraData {
        void* camera = nullptr;
        int mode = -2;
        int quality = -2;
    };

    GraphicsCameraData ReadGraphicsCameraData(void* data) {
        static const int cameraOffset = GetUnboxedGraphicsFieldOffset("CameraData", "camera");
        static const int modeOffset = GetUnboxedGraphicsFieldOffset("CameraData", "antialiasing");
        static const int qualityOffset = GetUnboxedGraphicsFieldOffset("CameraData", "antialiasingQuality");
        if (!data || cameraOffset < 0 || modeOffset < 0 || qualityOffset < 0) return {};
        auto bytes = static_cast<const uint8_t*>(data);
        GraphicsCameraData result;
        memcpy(&result.camera, bytes + cameraOffset, sizeof(result.camera));
        memcpy(&result.mode, bytes + modeOffset, sizeof(result.mode));
        memcpy(&result.quality, bytes + qualityOffset, sizeof(result.quality));
        return result;
    }


    DEFINE_HOOK(bool, ActorShadowPass_UpdateShadowData,
                (void* self, void* renderingData, void** settings, int resolution, void* method)) {
        const int requested = Config::useCustomeGraphicSettings ? NormalizeShadowResolution(Config::shadowResolution) : 0;
        if (requested > 0 && renderingData) {
            static const int cameraOffset = GetUnboxedGraphicsFieldOffset("RenderingData", "cameraData");
            static auto getMaxSize = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "SystemInfo", "get_maxTextureSize");
            if (cameraOffset >= 0 && getMaxSize) {
                auto camera = ReadGraphicsCameraData(static_cast<uint8_t*>(renderingData) + cameraOffset).camera;
                if (camera && camera == GetMainGraphicCamera() && requested <= getMaxSize->Invoke<int>()) {
                    resolution = requested;
                }
            }
        }
        return ActorShadowPass_UpdateShadowData_Orig(self, renderingData, settings, resolution, method);
    }

    DEFINE_HOOK(void, UniversalRenderPipeline_InitializeCameraData,
                (void* camera, void* additionalData, bool resolveFinalTarget, void* cameraData, void* method)) {
        const int requested = GetRequestedAntiAliasing();
        if ((!Config::dbgMode && requested < 0) || !camera || !additionalData || camera != GetMainGraphicCamera()) {
            return UniversalRenderPipeline_InitializeCameraData_Orig(camera, additionalData, resolveFinalTarget, cameraData, method);
        }
        static auto cameraClass = Il2cppUtils::GetClass("Unity.RenderPipelines.Universal.Runtime.dll", "UnityEngine.Rendering.Universal", "UniversalAdditionalCameraData");
        static auto modeField = cameraClass ? cameraClass->Get<UnityResolve::Field>("m_Antialiasing") : nullptr;
        static auto qualityField = cameraClass ? cameraClass->Get<UnityResolve::Field>("m_AntialiasingQuality") : nullptr;
        static auto postField = cameraClass ? cameraClass->Get<UnityResolve::Field>("m_RenderPostProcessing") : nullptr;
        static auto renderTypeField = cameraClass ? cameraClass->Get<UnityResolve::Field>("m_CameraType") : nullptr;
        if (!modeField || !qualityField || !postField || !renderTypeField ||
                Il2cppUtils::ClassGetFieldValue<int>(additionalData, renderTypeField) != 0) {
            return UniversalRenderPipeline_InitializeCameraData_Orig(camera, additionalData, resolveFinalTarget, cameraData, method);
        }
        const bool postEnabled = Il2cppUtils::ClassGetFieldValue<bool>(additionalData, postField);
        const int originalMode = Il2cppUtils::ClassGetFieldValue<int>(additionalData, modeField);
        const int originalQuality = Il2cppUtils::ClassGetFieldValue<int>(additionalData, qualityField);
        struct CameraAntiAliasingScope {
            void* data;
            UnityResolve::Field* modeField;
            UnityResolve::Field* qualityField;
            int mode;
            int quality;
            ~CameraAntiAliasingScope() {
                Il2cppUtils::ClassSetFieldValue(data, modeField, mode);
                Il2cppUtils::ClassSetFieldValue(data, qualityField, quality);
            }
        } scope{additionalData, modeField, qualityField, originalMode, originalQuality};
        if (requested >= 0 && (postEnabled || requested == 0)) {
            Il2cppUtils::ClassSetFieldValue(additionalData, modeField, requested);
            if (requested == 2) Il2cppUtils::ClassSetFieldValue(additionalData, qualityField, 2);
        }
        UniversalRenderPipeline_InitializeCameraData_Orig(camera, additionalData, resolveFinalTarget, cameraData, method);
        if (Config::dbgMode) {
            static void* lastCamera = nullptr;
            static int lastRequested = -3;
            static int lastMode = -3;
            static bool lastPost = false;
            const auto result = ReadGraphicsCameraData(cameraData);
            if (camera != lastCamera || requested != lastRequested || result.mode != lastMode || postEnabled != lastPost) {
                Log::DebugFmt("AntiAliasing: camera=%p requested=%d original=%d effective=%d quality=%d post=%d cameraDataValid=%d",
                              camera, requested, originalMode, result.mode, result.quality, postEnabled, result.camera == camera);
                lastCamera = camera;
                lastRequested = requested;
                lastMode = result.mode;
                lastPost = postEnabled;
            }
        }
    }

    DEFINE_HOOK(void, VLSRPCameraController_UpdateRenderTarget, (void* self, int width, int height, bool forceAlpha, void* method)) {
        if (!self || (width > 0 && height > 0)) {
            return VLSRPCameraController_UpdateRenderTarget_Orig(self, width, height, forceAlpha, method);
        }
        static auto cameraClass = Il2cppUtils::GetClass("vl-unity.Runtime.dll", "VL.Rendering", "VLSRPCameraController");
        static auto dynamicScaleField = cameraClass ? cameraClass->Get<UnityResolve::Field>("useDynamicScale") : nullptr;
        static auto destroyTarget = cameraClass ? cameraClass->Get<UnityResolve::Method>("DestroyTargetTexture") : nullptr;
        static auto getInstanceId = Il2cppUtils::GetMethod("UnityEngine.CoreModule.dll", "UnityEngine", "Object", "GetInstanceID");
        if (!dynamicScaleField || !destroyTarget || !getInstanceId) {
            return VLSRPCameraController_UpdateRenderTarget_Orig(self, width, height, forceAlpha, method);
        }
        static std::unordered_map<int32_t, bool> resolutionModes;
        const auto instanceId = getInstanceId->Invoke<int32_t>(self);
        const auto previousMode = resolutionModes.find(instanceId);
        const bool rebuild = previousMode == resolutionModes.end()
                ? Config::useCustomeGraphicSettings
                : previousMode->second != Config::useCustomeGraphicSettings;
        if (resolutionModes.size() > 128) resolutionModes.clear();
        resolutionModes[instanceId] = Config::useCustomeGraphicSettings;
        if (rebuild) destroyTarget->Invoke<void>(self);
        if (!Config::useCustomeGraphicSettings) {
            return VLSRPCameraController_UpdateRenderTarget_Orig(self, width, height, forceAlpha, method);
        }
        struct ResolutionScope {
            void* camera;
            void* previousCamera;
            UnityResolve::Field* dynamicScaleField;
            bool dynamicScale;

            ~ResolutionScope() {
                renderResolutionCamera = previousCamera;
                Il2cppUtils::ClassSetFieldValue(camera, dynamicScaleField, dynamicScale);
            }
        } scope{self, renderResolutionCamera, dynamicScaleField,
                Il2cppUtils::ClassGetFieldValue<bool>(self, dynamicScaleField)};
        renderResolutionCamera = self;
        Il2cppUtils::ClassSetFieldValue(self, dynamicScaleField, false);
        VLSRPCameraController_UpdateRenderTarget_Orig(self, width, height, forceAlpha, method);
    }

    DEFINE_HOOK(RenderResolution, VLUtility_GetLimitedResolution, (int32_t screenWidth, int32_t screenHeight,
            UnityResolve::UnityType::Vector2 aspectRatio, int32_t maxBufferPixel, float bufferScale, bool firstCall, void* method)) {
        if (!renderResolutionCamera || !firstCall || !Config::useCustomeGraphicSettings) {
            return VLUtility_GetLimitedResolution_Orig(screenWidth, screenHeight, aspectRatio, maxBufferPixel, bufferScale, firstCall, method);
        }
        const auto base = VLUtility_GetLimitedResolution_Orig(screenWidth, screenHeight, aspectRatio, 0, 1.0f, firstCall, method);
        const auto result = ScaleRenderResolution(base, Config::renderScale, Config::maxBufferPixel);
        if (Config::dbgMode || Config::debugImageResourceLog) {
            Log::DebugFmt("RenderResolution: camera=%p screen=%dx%d base=%dx%d result=%dx%d scale=%.3f max=%d dynamic=off",
                          renderResolutionCamera, screenWidth, screenHeight, base.width, base.height,
                          result.width, result.height, Config::renderScale, Config::maxBufferPixel);
        }
        return result;
    }

    bool InitBodyParts() {
        static auto isInit = false;
        if (isInit) return true;

        const auto Enum_GetValues = Il2cppUtils::GetMethod("mscorlib.dll", "System", "Enum", "GetValues");
        const auto Enum_GetNames = Il2cppUtils::GetMethod("mscorlib.dll", "System", "Enum", "GetNames");

        const auto HumanBodyBones_klass = Il2cppUtils::GetClass(
                "UnityEngine.AnimationModule.dll", "UnityEngine", "HumanBodyBones");

        const auto values = Enum_GetValues->Invoke<UnityResolve::UnityType::Array<int>*>(HumanBodyBones_klass->GetType())->ToVector();
        const auto names = Enum_GetNames->Invoke<UnityResolve::UnityType::Array<Il2cppString*>*>(HumanBodyBones_klass->GetType())->ToVector();
        if (values.size() != names.size()) {
            Log::ErrorFmt("InitBodyParts Error: values count: %ld, names count: %ld", values.size(), names.size());
            return false;
        }

        std::vector<std::string> namesVec{};
        namesVec.reserve(names.size());
        for (auto i :names) {
            namesVec.push_back(i->ToString());
        }
        IPCamera::bodyPartsEnum = Misc::CSEnum(namesVec, values);
        IPCamera::bodyPartsEnum.SetIndex(IPCamera::bodyPartsEnum.GetValueByName("Head"));
        isInit = true;
        return true;
    }

    void HideHead(UnityResolve::UnityType::GameObject* obj, const bool isFace) {
        static UnityResolve::UnityType::GameObject* lastFaceObj = nullptr;
        static UnityResolve::UnityType::GameObject* lastHairObj = nullptr;

#define lastHidedObj (isFace ? lastFaceObj : lastHairObj)

       static auto get_activeInHierarchy = reinterpret_cast<bool (*)(void*)>(
                Il2cppUtils::il2cpp_resolve_icall("UnityEngine.GameObject::get_activeInHierarchy()"));

        const auto isFirstPerson = IPCamera::GetCameraMode() == IPCamera::CameraMode::FIRST_PERSON;

        if (isFirstPerson && obj) {
            if (obj == lastHidedObj) return;
            if (lastHidedObj && IsNativeObjectAlive(lastHidedObj)/*&& get_activeInHierarchy(lastHidedObj)*/) {
                lastHidedObj->SetActive(true);
            }
            if (IsNativeObjectAlive(obj)) {
                obj->SetActive(false);
                lastHidedObj = obj;
            }
        }
        else {
            if (lastHidedObj && IsNativeObjectAlive(lastHidedObj)) {
                lastHidedObj->SetActive(true);
                lastHidedObj = nullptr;
            }
        }
    }

    DEFINE_HOOK(void, SolisActorController_LateUpdate, (void* self, void* mtd)) {
        static auto SolisActorController_klass = Il2cppUtils::GetClass("solis-submodule.Runtime.dll",
                                                                        "Solis.Common", "SolisActorController");
        static auto rootBody_field = SolisActorController_klass->Get<UnityResolve::Field>("_rootBody");
        static auto parentKlass = UnityResolve::Invoke<void*>("il2cpp_class_get_parent", SolisActorController_klass->address);

        if (!Config::enableFreeCamera || (IPCamera::GetCameraMode() == IPCamera::CameraMode::FREE)) {
            if (needRestoreHides) {
                needRestoreHides = false;
                HideHead(nullptr, false);
                HideHead(nullptr, true);
            }
            return SolisActorController_LateUpdate_Orig(self, mtd);
        }

        static auto GetHumanBodyBoneTransform_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(parentKlass, "GetHumanBodyBoneTransform", 1);
        static auto GetHumanBodyBoneTransform = reinterpret_cast<UnityResolve::UnityType::Transform* (*)(void*, int)>(
                GetHumanBodyBoneTransform_mtd->methodPointer
                );
        static auto get_index_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(SolisActorController_klass->address, "get_index", 0);
        static auto get_Index = get_index_mtd ? reinterpret_cast<int (*)(void*)>(
                get_index_mtd->methodPointer) : [](void*){return 0;};

        const auto currIndex = get_Index(self);
        if (currIndex == IPCamera::followCharaIndex) {
            static auto initPartsSuccess = InitBodyParts();
            static auto headBodyId = initPartsSuccess ? IPCamera::bodyPartsEnum.GetValueByName("Head") : 0xA;
            const auto isFirstPerson = IPCamera::GetCameraMode() == IPCamera::CameraMode::FIRST_PERSON;

            auto targetTrans = GetHumanBodyBoneTransform(self,
                                                         isFirstPerson ? headBodyId : IPCamera::bodyPartsEnum.GetCurrent().second);

            if (targetTrans) {
                cacheTrans = targetTrans;
                cacheRotation = cacheTrans->GetRotation();
                cachePosition = cacheTrans->GetPosition();
                cacheForward = cacheTrans->GetForward();
                cacheLookAt = cacheTrans->GetPosition() + cacheTrans->GetForward() * 3;

                auto rootBody = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Transform*>(self, rootBody_field);
                auto rootModel = rootBody->GetParent();
                auto rootModelChildCount = rootModel->GetChildCount();
                for (int i = 0; i < rootModelChildCount; i++) {
                    auto rootChild = rootModel->GetChild(i);
                    const auto childName = rootChild->GetName();
                    if (childName == "Root_Face") {
                        // 기존의 VLSkinningRenderer를 찾는 루프를 제거하고 
                        // Root_Face 오브젝트 자체를 바로 HideHead에 넘깁니다.
                        HideHead(rootChild->GetGameObject(), true);
                        needRestoreHides = true;
                    }
                    else if (childName == "Root_Hair") {
                        HideHead(rootChild->GetGameObject(), false);
                        needRestoreHides = true;
                    }
                }
            }
            else {
                cacheTrans = nullptr;
            }

        }

        SolisActorController_LateUpdate_Orig(self, mtd);
    }

#if ENABLE_BREAST_PARAM
    void UpdateSolisSwingBreastBones(void* breastBones) {
        if (!Config::enableBreastParam || !breastBones) return;

        static auto ActorSwingBreastBone_klass = Il2cppUtils::GetClass("ActorSwing.Runtime.dll", "ActorSwing",
                                                                       "ActorSwingBreastBone");
        static auto LimitInfo_klass = Il2cppUtils::GetClass("ActorSwing.Runtime.dll", "ActorSwing",
                                                            "LimitInfo");
        if (!ActorSwingBreastBone_klass || !LimitInfo_klass) return;

        static auto damping_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("damping");
        static auto stiffness_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("stiffness");
        static auto spring_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("spring");
        static auto average_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("average");
        static auto useArmCorrection_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("useArmCorrection");
        static auto leftBreast_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("leftBreast");
        static auto rightBreast_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("rightBreast");
        static auto leftBreastEnd_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("leftBreastEnd");
        static auto rightBreastEnd_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("rightBreastEnd");
        static auto limitInfo_field = ActorSwingBreastBone_klass->Get<UnityResolve::Field>("limitInfo");

        static auto limitInfo_useLimit_field = LimitInfo_klass->Get<UnityResolve::Field>("useLimit");
        static auto limitInfo_axisX_field = LimitInfo_klass->Get<UnityResolve::Field>("axisX");
        static auto limitInfo_axisY_field = LimitInfo_klass->Get<UnityResolve::Field>("axisY");
        static auto limitInfo_axisZ_field = LimitInfo_klass->Get<UnityResolve::Field>("axisZ");

        if (!damping_field || !stiffness_field || !spring_field || !average_field || !useArmCorrection_field ||
            !leftBreast_field || !rightBreast_field || !leftBreastEnd_field || !rightBreastEnd_field ||
            !limitInfo_field || !limitInfo_useLimit_field || !limitInfo_axisX_field ||
            !limitInfo_axisY_field || !limitInfo_axisZ_field) {
            return;
        }

        Il2cppUtils::Tools::CSListEditor<void*> listEditor(breastBones);
        for (auto bone : listEditor) {
            if (!bone) continue;

            if (Config::bUseScale) {
                auto leftBreast = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Transform*>(bone, leftBreast_field);
                auto rightBreast = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Transform*>(bone, rightBreast_field);
                auto leftBreastEnd = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Transform*>(bone, leftBreastEnd_field);
                auto rightBreastEnd = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Transform*>(bone, rightBreastEnd_field);

                const auto setScale = UnityResolve::UnityType::Vector3(Config::bScale, Config::bScale, Config::bScale);
                if (leftBreast) leftBreast->SetLocalScale(setScale);
                if (rightBreast) rightBreast->SetLocalScale(setScale);
                if (leftBreastEnd) leftBreastEnd->SetLocalScale(setScale);
                if (rightBreastEnd) rightBreastEnd->SetLocalScale(setScale);
            }

            auto limitInfo = Il2cppUtils::ClassGetFieldValue<void*>(bone, limitInfo_field);
            if (limitInfo) {
                if (!Config::bUseLimit) {
                    Il2cppUtils::ClassSetFieldValue(limitInfo, limitInfo_useLimit_field, 0);
                }
                else {
                    Il2cppUtils::ClassSetFieldValue(limitInfo, limitInfo_useLimit_field, 1);
                    auto axisX = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Vector2Int>(limitInfo, limitInfo_axisX_field);
                    auto axisY = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Vector2Int>(limitInfo, limitInfo_axisY_field);
                    auto axisZ = Il2cppUtils::ClassGetFieldValue<UnityResolve::UnityType::Vector2Int>(limitInfo, limitInfo_axisZ_field);
                    axisX.m_X *= Config::bLimitXx;
                    axisX.m_Y *= Config::bLimitXy;
                    axisY.m_X *= Config::bLimitYx;
                    axisY.m_Y *= Config::bLimitYy;
                    axisZ.m_X *= Config::bLimitZx;
                    axisZ.m_Y *= Config::bLimitZy;
                    Il2cppUtils::ClassSetFieldValue(limitInfo, limitInfo_axisX_field, axisX);
                    Il2cppUtils::ClassSetFieldValue(limitInfo, limitInfo_axisY_field, axisY);
                    Il2cppUtils::ClassSetFieldValue(limitInfo, limitInfo_axisZ_field, axisZ);
                }
            }

            Il2cppUtils::ClassSetFieldValue(bone, damping_field, Config::bDamping);
            Il2cppUtils::ClassSetFieldValue(bone, stiffness_field, Config::bStiffness);
            Il2cppUtils::ClassSetFieldValue(bone, spring_field, Config::bSpring);
            Il2cppUtils::ClassSetFieldValue(bone, average_field, Config::bAverage);
            Il2cppUtils::ClassSetFieldValue(bone, useArmCorrection_field, Config::bUseArmCorrection);
        }
    }
#endif

#if ENABLE_BREAST_PARAM
    DEFINE_HOOK(void*, SolisActorController_InitializeActorSwing_GetBreastBones,
        (void* self, void* modelParts, void* mtd)) {
        auto ret = SolisActorController_InitializeActorSwing_GetBreastBones_Orig(self, modelParts, mtd);
        UpdateSolisSwingBreastBones(ret);
        return ret;
    }
#endif

#if ENABLE_BREAST_PARAM
    // The game's breast physics (ActorSwing.ActorSwingJob, a Burst job) advances exactly one fixed
    // step per animation evaluation, so it runs faster at higher frame rates. We keep a "committed"
    // copy of the job's NativeList<ActorSwingJobBreastBone> and, on frames that must not count as a
    // physics tick, restore that copy so the extra simulation step is discarded.
    namespace BreastPhysicsRate {
        struct RigState {
            void* listPtr = nullptr;
            int32_t length = 0;
            std::vector<uint8_t> committed;
            bool dirty = true;
            bool pendingCommit = false;
            float acc = 0.0f;
            int32_t lastFrame = -1;
        };
        std::unordered_map<void*, RigState> g_states; // main thread only

        namespace {
            struct Fields {
                UnityResolve::Field* job = nullptr;
                UnityResolve::Field* breastBones = nullptr;
                size_t elemSize = 0x13C;
                bool resolved = false;
                bool attempted = false;
            };

            Fields& GetFields() {
                static Fields fields;
                if (fields.resolved || fields.attempted) return fields;
                fields.attempted = true;

                auto rigKlass = Il2cppUtils::GetClass("ActorSwing.Runtime.dll", "ActorSwing", "ActorSwingRig");
                auto jobKlass = Il2cppUtils::GetClass("ActorSwing.Runtime.dll", "ActorSwing", "ActorSwingJob");
                auto boneKlass = Il2cppUtils::GetClass("ActorSwing.Runtime.dll", "ActorSwing",
                                                       "ActorSwingJobBreastBone");
                if (!rigKlass || !jobKlass || !boneKlass) {
                    Log::Error("BreastPhysicsRate: ActorSwing classes not found; fixed-rate physics disabled.");
                    return fields;
                }

                fields.job = rigKlass->Get<UnityResolve::Field>("_job");
                fields.breastBones = jobKlass->Get<UnityResolve::Field>("breastBones");
                if (!fields.job || !fields.breastBones) {
                    Log::Error("BreastPhysicsRate: _job / breastBones fields not found; fixed-rate physics disabled.");
                    return fields;
                }

                uint32_t align = 0;
                const uint32_t valueSize = UnityResolve::Invoke<uint32_t>("il2cpp_class_value_size",
                                                                          boneKlass->address, &align);
                size_t elemSize = static_cast<size_t>(valueSize);
                if (elemSize < 0x100 || elemSize > 0x400) elemSize = 0x13C;
                fields.elemSize = elemSize;

                Log::InfoFmt("BreastPhysicsRate: _job offset=0x%X breastBones offset=0x%X elementSize=0x%X",
                             static_cast<unsigned>(fields.job->offset),
                             static_cast<unsigned>(fields.breastBones->offset),
                             static_cast<unsigned>(fields.elemSize));
                fields.resolved = true;
                return fields;
            }

            using FrameCountFn = int32_t (*)();

            FrameCountFn GetFrameCount() {
                static FrameCountFn fn = reinterpret_cast<FrameCountFn>(
                        Il2cppUtils::il2cpp_resolve_icall("UnityEngine.Time::get_frameCount()"));
                return fn;
            }
        }

        void ApplyBreastPhysicsRate(void* rig) {
            if (!rig) return;

            if (!Config::enableBreastParam || !Config::bLockPhysicsFps || Config::bPhysicsFps <= 0) {
                g_states.erase(rig);
                return;
            }

            auto& fields = GetFields();
            if (!fields.resolved) return;

            auto frameFn = GetFrameCount();
            if (!frameFn) return;

            const int32_t frame = frameFn();
            auto& st = g_states[rig];
            if (st.lastFrame == frame) return;
            st.lastFrame = frame;

            void* jobObj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(rig) + fields.job->offset);
            if (!jobObj) {
                g_states.erase(rig);
                return;
            }

            uint8_t* nativeList = reinterpret_cast<uint8_t*>(jobObj) + fields.breastBones->offset;
            uint8_t* unsafeList = *reinterpret_cast<uint8_t**>(nativeList);
            if (!unsafeList) return;

            void* ptr = *reinterpret_cast<void**>(unsafeList);
            const int32_t len = *reinterpret_cast<int32_t*>(unsafeList + 8);
            if (!ptr || len <= 0 || len > 8) return;

            const size_t bytes = static_cast<size_t>(len) * fields.elemSize;

            if (st.dirty || ptr != st.listPtr || len != st.length || st.committed.size() != bytes) {
                st.committed.resize(bytes);
                std::memcpy(st.committed.data(), ptr, bytes);
                st.listPtr = ptr;
                st.length = len;
                st.dirty = false;
                st.acc = 0.0f;
            }
            else if (st.pendingCommit) {
                std::memcpy(st.committed.data(), ptr, bytes);
            }
            else {
                std::memcpy(ptr, st.committed.data(), bytes);
            }

            const int fps = std::clamp(Config::bPhysicsFps, 1, 240);
            const float step = 1.0f / static_cast<float>(fps);
            float dt = UnityResolve::UnityType::Time::GetDeltaTime();
            if (!(dt > 0)) dt = 0;
            st.acc += dt;
            if (st.acc >= step) {
                st.acc -= step;
                if (st.acc > step) st.acc = step;
                st.pendingCommit = true;
            }
            else {
                st.pendingCommit = false;
            }
        }
    }

    DEFINE_HOOK(void, ActorSwingRig_UpdateConstraints, (void* self, void* mtd)) {
        BreastPhysicsRate::ApplyBreastPhysicsRate(self);
        ActorSwingRig_UpdateConstraints_Orig(self, mtd);
    }

    DEFINE_HOOK(void, ActorSwingRig_ResetBreastBone, (void* self, void* mtd)) {
        ActorSwingRig_ResetBreastBone_Orig(self, mtd);
        auto it = BreastPhysicsRate::g_states.find(self);
        if (it != BreastPhysicsRate::g_states.end()) it->second.dirty = true;
    }

    DEFINE_HOOK(void, ActorSwingRig_Destroy, (void* self, void* mtd)) {
        BreastPhysicsRate::g_states.erase(self);
        ActorSwingRig_Destroy_Orig(self, mtd);
    }
#endif

    void StartInjectFunctions() {
        const auto hookInstaller = Plugin::GetInstance().GetHookInstaller();

        UnityResolve::Init(hookInstaller->GetIl2CppLibraryHandle(),
            UnityResolve::Mode::Il2Cpp, Config::lazyInit);

        ADD_HOOK(AssetBundle_LoadAssetAsync, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.AssetBundle::LoadAssetAsync_Internal(System.String,System.Type)"));
        ADD_HOOK(AssetBundleRequest_GetResult, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.AssetBundleRequest::GetResult()"));
        ADD_HOOK(Resources_Load, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.ResourcesAPIInternal::Load(System.String,System.Type)"));

        ADD_HOOK(I18nHelper_SetUpI18n, Il2cppUtils::GetMethodPointer("quaunity-ui.Runtime.dll", "Qua.UI",
                                                                     "I18nHelper", "SetUpI18n"));
        ADD_HOOK(I18nHelper_SetValue, Il2cppUtils::GetMethodPointer("quaunity-ui.Runtime.dll", "Qua.UI",
                                                                     "I18n", "SetValue"));

        auto advPresenterClass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.OutGame",
                                                       "ADVEnginePresenter");
        auto advUserNameMethod = advPresenterClass
                ? Il2cppUtils::il2cpp_class_get_method_from_name(advPresenterClass->address,
                                                                 "get_UserName", 0)
                : nullptr;
        if (advUserNameMethod) {
            ADD_HOOK(ADVEnginePresenterBase_get_UserName, advUserNameMethod->methodPointer);
        } else {
            Log::Error("ADVEnginePresenterBase.get_UserName not found");
        }
        auto storyLogModelClass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.OutGame",
                                                        "StoryLogListItemModel");
        auto storyLogLineCountMethod = storyLogModelClass
                ? Il2cppUtils::il2cpp_class_get_method_from_name(storyLogModelClass->address,
                                                                 "get_LineCount", 0)
                : nullptr;
        if (storyLogLineCountMethod) {
            ADD_HOOK(StoryLogListItemModel_get_LineCount, storyLogLineCountMethod->methodPointer);
        } else {
            Log::Error("StoryLogListItemModel.get_LineCount not found");
        }
        ADD_HOOK(MessageDetail_GetReplacedMessage, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Proto.Master", "MessageDetail",
                "GetReplacedMessage"));
        ADD_HOOK(MessageDetail_GetNotificationText, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Proto.Master", "MessageDetail",
                "GetNotificationText"));

        //ADD_HOOK(UI_I18n_GetOrDefault, Il2cppUtils::GetMethodPointer("quaunity-ui.Runtime.dll", "Qua.UI",
        //                                                             "I18n", "GetOrDefault"));

        ADD_HOOK(TextMeshProUGUI_Awake, Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
                                                                      "TextMeshProUGUI", "Awake"));

        // TMP_FontAsset.Awake 훅: SourceSansPro-Regular (UABEA 교체본) 로드 시점 캡처
        ADD_HOOK(TMP_FontAsset_Awake, Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
                                                                    "TMP_FontAsset", "Awake"));

        ADD_HOOK(TMP_Text_set_text, Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
                                                                  "TMP_Text", "set_text"));
        auto addrSetText1 = Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
                                                                  "TMP_Text", "SetText",
                                                                  {"System.String"});
        ADD_HOOK(TMP_Text_SetText_1, addrSetText1);

        ADD_HOOK(TMP_Text_PopulateTextBackingArray, Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
                                                                  "TMP_Text", "PopulateTextBackingArray",
                                                                  {"System.String", "System.Int32", "System.Int32"}));

        auto addrSetText2 = Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
            "TMP_Text", "SetText",
            { "System.String", "System.Boolean" });
        if (addrSetText2 && addrSetText2 != addrSetText1) {
            ADD_HOOK(TMP_Text_SetText_2, addrSetText2);
        }

        ADD_HOOK(TextField_set_value, Il2cppUtils::GetMethodPointer("UnityEngine.UIElementsModule.dll", "UnityEngine.UIElements",
                                                                  "TextField", "set_value"));

        // Legacy UnityEngine.UI.Text hook
        {
            auto uiTextPtr = Il2cppUtils::GetMethodPointer("UnityEngine.UI.dll", "UnityEngine.UI",
                                                           "Text", "set_text");
            if (uiTextPtr) {
                ADD_HOOK(UIText_set_text, uiTextPtr);
            }
            else {
                Log::InfoFmt("UIText_set_text: method not found, legacy UI.Text hook skipped.");
            }
        }

        ADD_HOOK(TMP_Text_SetCharArray, Il2cppUtils::GetMethodPointer("Unity.TextMeshPro.dll", "TMPro",
            "TMP_Text", "SetCharArray", {"System.Char[]", "System.Int32", "System.Int32"}));
        /* SQL query functions, not recommended
        // Example of converting byte[] u8 string to std::string below
        auto query = reinterpret_cast<UnityResolve::UnityType::Array<UnityResolve::UnityType::Byte>*>(mtd);
        auto data_ptr = reinterpret_cast<std::uint8_t*>(query->GetData());
        std::string qS(data_ptr, data_ptr + lastLength);

        ADD_HOOK(PreparedStatement_ExecuteQuery, Il2cppUtils::GetMethodPointer("quaunity-master-manager.Runtime.dll", "Qua.Master.SQLite",
                                                                               "PreparedStatement", "ExecuteQuery", {"System.String"}));
        ADD_HOOK(PreparedStatement_ExecuteQuery_u8, Il2cppUtils::GetMethodPointer("quaunity-master-manager.Runtime.dll", "Qua.Master.SQLite",
                                                                                  "PreparedStatement", "ExecuteQuery", {"*", "*"}));
        ADD_HOOK(PreparedStatement_FinalizeStatement, Il2cppUtils::GetMethodPointer("quaunity-master-manager.Runtime.dll", "Qua.Master.SQLite",
                                                                                  "PreparedStatement", "FinalizeStatement"));
       */

        ADD_HOOK(MessageExtensions_MergeFrom, Il2cppUtils::GetMethodPointer("Google.Protobuf.dll", "Google.Protobuf",
                                                                            "MessageExtensions", "MergeFrom", {"Google.Protobuf.IMessage", "System.ReadOnlySpan<System.Byte>"}));

        ADD_HOOK(OctoCaching_GetResourceFileName, Il2cppUtils::GetMethodPointer("Octo.dll", "Octo.Caching",
                                                                     "OctoCaching", "GetResourceFileName"));

        ADD_HOOK(OctoResourceLoader_LoadFromCacheOrDownload,
                 Il2cppUtils::GetMethodPointer("Octo.dll", "Octo.Loader",
                                               "OctoResourceLoader", "LoadFromCacheOrDownload",
                                               {"System.String", "System.Action<System.String,Octo.LoadError>", "Octo.OnDownloadProgress"}));

        // Hair and outfit pack models.
        {
            void* assetBundleLoaderAddr = Il2cppUtils::GetMethodPointer(
                    "Octo.dll", "Octo.Loader", "OctoAssetBundleLoader", "LoadFromCacheOrDownload",
                    {"System.String", "System.Action<UnityEngine.AssetBundle,Octo.LoadError>", "Octo.OnDownloadProgress"});
            if (assetBundleLoaderAddr) {
                ADD_HOOK(OctoAssetBundleLoader_LoadFromCacheOrDownload, assetBundleLoaderAddr);
                Log::InfoFmt("[ModelReplace] Hook installed: OctoAssetBundleLoader.LoadFromCacheOrDownload at %p", assetBundleLoaderAddr);
            } else {
                Log::ErrorFmt("[ModelReplace] Hook not installed: OctoAssetBundleLoader.LoadFromCacheOrDownload not found");
                if (Config::lazyInit) UnityResolveProgress::classProgress.current++;
            }
        }

        ADD_HOOK(Image_set_sprite,
                 Il2cppUtils::GetMethodPointer("UnityEngine.UI.dll", "UnityEngine.UI",
                                               "Image", "set_sprite", {"UnityEngine.Sprite"}));

        ADD_HOOK(Image_set_overrideSprite,
                 Il2cppUtils::GetMethodPointer("UnityEngine.UI.dll", "UnityEngine.UI",
                                               "Image", "set_overrideSprite", {"UnityEngine.Sprite"}));

        ADD_HOOK(RawImage_set_texture,
                 Il2cppUtils::GetMethodPointer("UnityEngine.UI.dll", "UnityEngine.UI",
                                               "RawImage", "set_texture", {"UnityEngine.Texture"}));

        ADD_HOOK(Graphic_OnEnable,
                 Il2cppUtils::GetMethodPointer("UnityEngine.UI.dll", "UnityEngine.UI",
                                               "Graphic", "OnEnable", {}));
        ADD_HOOK(AssetBundle_LoadAsset,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AssetBundleModule.dll", "UnityEngine",
                                               "AssetBundle", "LoadAsset", {"System.String"}));

        ADD_HOOK(OnDownloadProgress_Invoke,
                 Il2cppUtils::GetMethodPointer("Octo.dll", "Octo",
                                               "OnDownloadProgress", "Invoke"));

        
        auto loadLiveResultPtr = Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Live",
                                                               "LiveUtility", "LoadLiveResult",
                                                               {"Solis.Live.LiveStartTransitionData"});
        LiveUtility_LoadLiveResult_Call = reinterpret_cast<LiveUtility_LoadLiveResult_Type>(loadLiveResultPtr);
        ADD_HOOK(LiveUtility_LoadLiveScene_FullSkip,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Live",
                                               "LiveUtility", "LoadLiveScene",
                                               {"Solis.Live.LiveStartTransitionData", "System.Boolean"}));

        auto Solis_UserCostumeCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                       "UserCostumeCollection");
        if (Solis_UserCostumeCollection_klass) {
            auto FindBy_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserCostumeCollection_klass->address, "FindBy", 1);
            if (FindBy_mtd) {
                ADD_HOOK(Solis_UserCostumeCollection_FindBy, FindBy_mtd->methodPointer);
            }

            auto GetAllList_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserCostumeCollection_klass->address, "GetAllList", 1);
            if (GetAllList_mtd) {
                ADD_HOOK(Solis_UserCostumeCollection_GetAllList, GetAllList_mtd->methodPointer);
            }

            auto Exists_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserCostumeCollection_klass->address, "Exists", 1);
            if (Exists_mtd) {
                ADD_HOOK(Solis_UserCostumeCollection_Exists, Exists_mtd->methodPointer);
            }

            auto GetSortedCharacterCostumes_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserCostumeCollection_klass->address, "GetSortedCharacterCostumes", 1);
            if (GetSortedCharacterCostumes_mtd) {
                ADD_HOOK(Solis_UserCostumeCollection_GetSortedCharacterCostumes, GetSortedCharacterCostumes_mtd->methodPointer);
            }

            auto GetOrderSortedCharacterCostumes_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserCostumeCollection_klass->address, "GetOrderSortedCharacterCostumes", 1);
            if (GetOrderSortedCharacterCostumes_mtd) {
                ADD_HOOK(Solis_UserCostumeCollection_GetOrderSortedCharacterCostumes, GetOrderSortedCharacterCostumes_mtd->methodPointer);
            }
        }

        auto Solis_UserHairCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                    "UserHairCollection");
        if (Solis_UserHairCollection_klass) {
            auto GetAllList_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserHairCollection_klass->address, "GetAllList", 1);
            if (GetAllList_mtd) {
                ADD_HOOK(Solis_UserHairCollection_GetAllList, GetAllList_mtd->methodPointer);
            }

            auto Exists_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserHairCollection_klass->address, "Exists", 1);
            if (Exists_mtd) {
                ADD_HOOK(Solis_UserHairCollection_Exists, Exists_mtd->methodPointer);
            }

            auto GetSortedCharacterHairs_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserHairCollection_klass->address, "GetSortedCharacterHairs", 3);
            if (GetSortedCharacterHairs_mtd) {
                ADD_HOOK(Solis_UserHairCollection_GetSortedCharacterHairs, GetSortedCharacterHairs_mtd->methodPointer);
            }

            auto GetSortedCharacterOrnamentHairs_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserHairCollection_klass->address, "GetSortedCharacterOrnamentHairs", 1);
            if (GetSortedCharacterOrnamentHairs_mtd) {
                ADD_HOOK(Solis_UserHairCollection_GetSortedCharacterOrnamentHairs,
                         GetSortedCharacterOrnamentHairs_mtd->methodPointer);
            }

            auto ExistsCharacterOrnamentHair_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserHairCollection_klass->address, "ExistsCharacterOrnamentHair", 1);
            if (ExistsCharacterOrnamentHair_mtd) {
                ADD_HOOK(Solis_UserHairCollection_ExistsCharacterOrnamentHair,
                         ExistsCharacterOrnamentHair_mtd->methodPointer);
            }
        }

        auto Solis_UserPhotoPoseCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                         "UserPhotoPoseCollection");
        if (Solis_UserPhotoPoseCollection_klass) {
            auto GetUserPhotoPoses_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    Solis_UserPhotoPoseCollection_klass->address, "GetUserPhotoPoses", 2);
            if (GetUserPhotoPoses_mtd) {
                ADD_HOOK(Solis_UserPhotoPoseCollection_GetUserPhotoPoses, GetUserPhotoPoses_mtd->methodPointer);
            }
        }

        ADD_HOOK(Solis_CostumeSpecifierExtensions_IsAppropriateCostume,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Data",
                                               "CostumeSpecifierExtensions", "IsAppropriateCostume"));
        ADD_HOOK(Solis_Hair_IsWearableCostume,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Hair", "IsWearableCostume"));
        ADD_HOOK(Solis_Costume_get_IsUserUnavailable,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Costume", "get_IsUserUnavailable"));
        ADD_HOOK(Solis_Costume_get_IsDisableAdmin,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Costume", "get_IsDisableAdmin"));
        ADD_HOOK(Solis_Hair_get_IsDisableAdmin,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Hair", "get_IsDisableAdmin"));
        ADD_HOOK(Solis_PhotoPose_IsReleased,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "PhotoPose", "IsReleased"));
        ADD_HOOK(Solis_Costume_get_ImpossiblePhotoPoseTypes,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Costume", "get_ImpossiblePhotoPoseTypes"));
        ADD_HOOK(Solis_Hair_get_ImpossiblePhotoPoseTypes,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Master",
                                               "Hair", "get_ImpossiblePhotoPoseTypes"));
        ADD_HOOK(Solis_ActorCostume_get_SdHair,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Data",
                                               "ActorCostume", "get_SdHair"));
        ADD_HOOK(Solis_ActorCostume_GetCurrentIntersectedPoseTypes,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Data",
                                               "ActorCostume", "GetCurrentIntersectedPoseTypes"));
        ADD_HOOK(Solis_ActorCostume_GetExpressionIntersectedPoseTypes,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Data",
                                               "ActorCostume", "GetExpressionIntersectedPoseTypes"));
        ADD_HOOK(Solis_ActivityCharacterSelectCommonModel_IsAppropriateCostume,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "ActivityCharacterSelectCommonModel", "IsAppropriateCostume"));
        ADD_HOOK(Solis_RefreshLevelSelectScreenModel_IsAppropriateCostume,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "RefreshLevelSelectScreenModel", "IsAppropriateCostume"));
        ADD_HOOK(Solis_CostumeChangeSheetModel_IsWearableCostume,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "CostumeChangeSheetModel", "IsWearableCostume"));

        auto Solis_UserMusicCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                     "UserMusicCollection");
        if (Solis_UserMusicCollection_klass) {
            auto GetAllList_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserMusicCollection_klass->address, "GetAllList", 1);
            if (GetAllList_mtd) {
                ADD_HOOK(Solis_UserMusicCollection_GetAllList, GetAllList_mtd->methodPointer);
            }

            auto Exists_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserMusicCollection_klass->address, "Exists", 1);
            if (Exists_mtd) {
                ADD_HOOK(Solis_UserMusicCollection_Exists, Exists_mtd->methodPointer);
            }
        }

        auto Solis_UserCharacterMusicCollection_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.User",
                                                                              "UserCharacterMusicCollection");
        if (Solis_UserCharacterMusicCollection_klass) {
            auto Exists_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(Solis_UserCharacterMusicCollection_klass->address, "Exists", 2);
            if (Exists_mtd) {
                ADD_HOOK(Solis_UserCharacterMusicCollection_Exists, Exists_mtd->methodPointer);
            }
        }

        ADD_HOOK(Solis_PhotoMusic_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoMusic", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoPanoramaMusic_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoPanoramaMusic", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoContestQuestMusic_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoContestQuestMusic", "get_IsUnlocked"));
        ADD_HOOK(Solis_SpecialPhotoQuestMusicInfo_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "SpecialPhotoQuestMusicInfo", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoActivity_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoActivity", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoContestActivity_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoContestActivity", "get_IsUnlocked"));
        ADD_HOOK(Solis_SpecialPhotoActivityInfo_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "SpecialPhotoActivityInfo", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoStage_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoStage", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoContestQuestStage_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoContestQuestStage", "get_IsUnlocked"));
        ADD_HOOK(Solis_SpecialPhotoQuestStage_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "SpecialPhotoQuestStage", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoContestSectionInfo_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoContestSectionInfo", "get_IsUnlocked"));
        ADD_HOOK(Solis_PhotoExpression_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "PhotoExpression", "get_IsUnlocked"));
        ADD_HOOK(Solis_SpecialPhotoShootingInfo_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.Common.Proto.Api",
                                               "SpecialPhotoShootingInfo", "get_IsUnlocked"));
        ADD_HOOK(Solis_ActivityPhotographyGridListItemModel_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "ActivityPhotographyGridListItemModel", "get_IsUnlocked"));
        ADD_HOOK(Solis_ExpressionPhotographyGridListItemModel_get_IsUnlocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "ExpressionPhotographyGridListItemModel", "get_IsUnlocked"));
        ADD_HOOK(Solis_LivePhotographyMusicListItemModel_get_IsUnLocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "LivePhotographyMusicListItemModel", "get_IsUnLocked"));
        ADD_HOOK(Solis_LivePhotographyMusicListItemModel_set_IsUnLocked,
                 Il2cppUtils::GetMethodPointer("Assembly-CSharp.dll", "Solis.OutGame",
                                               "LivePhotographyMusicListItemModel", "set_IsUnLocked"));

        auto Solis_ApiPhoto_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                          "Api/Photo");
        if (Solis_ApiPhoto_klass) {
            auto Photo_c_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                       "Api/Photo/<>c");
            if (Photo_c_klass) {
                auto CheckShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CheckShootingAsync>b__26_0", 4);
                if (CheckShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CheckShootingAsync_Call, CheckShootingAsyncCall_mtd->methodPointer);
                }

                auto CheckSpecialShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CheckSpecialShootingAsync>b__42_0", 4);
                if (CheckSpecialShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CheckSpecialShootingAsync_Call, CheckSpecialShootingAsyncCall_mtd->methodPointer);
                }

                auto CheckExpressionShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CheckExpressionShootingAsync>b__66_0", 4);
                if (CheckExpressionShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CheckExpressionShootingAsync_Call,
                             CheckExpressionShootingAsyncCall_mtd->methodPointer);
                }

                auto CreateShootingsAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CreateShootingsAsync>b__29_0", 4);
                if (CreateShootingsAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CreateShootingsAsync_Call, CreateShootingsAsyncCall_mtd->methodPointer);
                }

                auto CreateSpecialShootingsAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CreateSpecialShootingsAsync>b__45_0", 4);
                if (CreateSpecialShootingsAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CreateSpecialShootingsAsync_Call,
                             CreateSpecialShootingsAsyncCall_mtd->methodPointer);
                }

                auto CreateExpressionShootingsAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Photo_c_klass->address, "<CreateExpressionShootingsAsync>b__69_0", 4);
                if (CreateExpressionShootingsAsyncCall_mtd) {
                    ADD_HOOK(Solis_Photo_CreateExpressionShootingsAsync_Call,
                             CreateExpressionShootingsAsyncCall_mtd->methodPointer);
                }
            }
        }

        auto Solis_ApiPhotoContest_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                                 "Api/PhotoContest");
        if (Solis_ApiPhotoContest_klass) {
            auto PhotoContest_c_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                              "Api/PhotoContest/<>c");
            if (PhotoContest_c_klass) {
                auto CheckShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        PhotoContest_c_klass->address, "<CheckShootingAsync>b__15_0", 4);
                if (CheckShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_PhotoContest_CheckShootingAsync_Call, CheckShootingAsyncCall_mtd->methodPointer);
                }

                auto SubmitShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        PhotoContest_c_klass->address, "<SubmitShootingAsync>b__18_0", 4);
                if (SubmitShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_PhotoContest_SubmitShootingAsync_Call, SubmitShootingAsyncCall_mtd->methodPointer);
                }
            }
        }

        auto Solis_ApiPhotoPanorama_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                                  "Api/PhotoPanorama");
        if (Solis_ApiPhotoPanorama_klass) {
            auto PhotoPanorama_c_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                               "Api/PhotoPanorama/<>c");
            if (PhotoPanorama_c_klass) {
                auto CheckShootingAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        PhotoPanorama_c_klass->address, "<CheckShootingAsync>b__5_0", 4);
                if (CheckShootingAsyncCall_mtd) {
                    ADD_HOOK(Solis_PhotoPanorama_CheckShootingAsync_Call, CheckShootingAsyncCall_mtd->methodPointer);
                }

                auto CreateShootingsAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        PhotoPanorama_c_klass->address, "<CreateShootingsAsync>b__8_0", 4);
                if (CreateShootingsAsyncCall_mtd) {
                    ADD_HOOK(Solis_PhotoPanorama_CreateShootingsAsync_Call,
                             CreateShootingsAsyncCall_mtd->methodPointer);
                }
            }
        }

        auto Solis_ApiCostume_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                            "Api/Costume");
        if (Solis_ApiCostume_klass) {
            auto Costume_c_klass = Il2cppUtils::GetClass("Assembly-CSharp.dll", "Solis.Common.Network",
                                                         "Api/Costume/<>c");
            if (Costume_c_klass) {
                auto SetCostumeAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Costume_c_klass->address, "<SetCostumeAsync>b__3_0", 4);
                if (SetCostumeAsyncCall_mtd) {
                    ADD_HOOK(Solis_Costume_SetCostumeAsync_Call, SetCostumeAsyncCall_mtd->methodPointer);
                }

                auto SetLiveCostumeAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Costume_c_klass->address, "<SetLiveCostumeAsync>b__6_0", 4);
                if (SetLiveCostumeAsyncCall_mtd) {
                    ADD_HOOK(Solis_Costume_SetLiveCostumeAsync_Call, SetLiveCostumeAsyncCall_mtd->methodPointer);
                }

                auto CheckBulkAsyncCall_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                        Costume_c_klass->address, "<CheckBulkAsync>b__12_0", 4);
                if (CheckBulkAsyncCall_mtd) {
                    ADD_HOOK(Solis_Costume_CheckBulkAsync_Call, CheckBulkAsyncCall_mtd->methodPointer);
                }
            }
        }

        // CharacterCostumeScreenPresenter.CheckBulkAsync returns UniTask by value.
        // Hooking this async state-machine entry directly is unstable on arm64/houdini;
        // keep the lower-level Costume:CheckBulk request sanitizer instead.

//        ADD_HOOK(UIManager_UpdateRenderTarget,
//                 Il2cppUtils::GetMethodPointer("ADV.Runtime.dll", "Solis.ADV",
//                                               "UIManager", "UpdateRenderTarget"));
        ADD_HOOK(VLSRPCameraController_UpdateRenderTarget,
                 Il2cppUtils::GetMethodPointer("vl-unity.Runtime.dll", "VL.Rendering",
                                               "VLSRPCameraController", "UpdateRenderTarget",
                                               {"System.Int32", "System.Int32", "System.Boolean"}));

        ADD_HOOK(VLUtility_GetLimitedResolution,
                 Il2cppUtils::GetMethodPointer("vl-unity.Runtime.dll", "VL",
                                               "VLUtility", "GetLimitedResolution",
                                               {"System.Int32", "System.Int32", "UnityEngine.Vector2", "System.Int32", "System.Single", "System.Boolean"}));

        ADD_HOOK(SolisActorController_LateUpdate,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisActorController", "LateUpdate"));

#if ENABLE_BREAST_PARAM
        auto SolisActorController_c_klass = Il2cppUtils::GetClass("solis-submodule.Runtime.dll", "Solis.Common",
                                                                  "SolisActorController/<>c");
        if (SolisActorController_c_klass) {
            auto GetBreastBones_mtd = Il2cppUtils::il2cpp_class_get_method_from_name(
                    SolisActorController_c_klass->address, "<InitializeActorSwing>b__64_3", 1);
            if (GetBreastBones_mtd) {
                ADD_HOOK(SolisActorController_InitializeActorSwing_GetBreastBones,
                         GetBreastBones_mtd->methodPointer);
            }
        }

        ADD_HOOK(ActorSwingRig_UpdateConstraints,
                 Il2cppUtils::GetMethodPointer("ActorSwing.Runtime.dll", "ActorSwing", "ActorSwingRig",
                                               "UpdateConstraints"));
        ADD_HOOK(ActorSwingRig_ResetBreastBone,
                 Il2cppUtils::GetMethodPointer("ActorSwing.Runtime.dll", "ActorSwing", "ActorSwingRig",
                                               "ResetBreastBone"));
        ADD_HOOK(ActorSwingRig_Destroy,
                 Il2cppUtils::GetMethodPointer("ActorSwing.Runtime.dll", "ActorSwing", "ActorSwingRig",
                                               "Destroy"));
#endif

        PrivateServer::Install(hookInstaller);

        // Love (MoshiKoi) refresh after an ending. Only the private server resets
        // the route and records the cleared ending, so gate on its toggle.
        if (Config::privateServerEnabled) {
            ADD_HOOK(LoveWindowPresenter_get_Model, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "get_Model"));
            ADD_HOOK(LoveWindowPresenter_GetLoveTopResponse, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "GetLoveTopResponse"));
            ADD_HOOK(LoveWindowPresenter_InitializeAsync, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "InitializeAsync",
                    {"*", "*"}));
            ADD_HOOK(LoveWindowPresenter_OnCloseOutAsync, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "OnCloseOutAsync",
                    {"*", "*"}));
            ADD_HOOK(LoveWindowPresenter_SetLoveInfoAsync, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowPresenter", "SetLoveInfoAsync",
                    {"*", "*"}));
            ADD_HOOK(LoveFullScreenLoading_StartLoading, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveFullScreenLoading", "StartLoading"));
            // ADD_HOOK expands its address argument more than once, so resolve first.
            if (const auto loadExtraMoveNext = LoveRefresh::ResolveLoadExtraMoveNext()) {
                ADD_HOOK(LoveWindowPresenter_LoadExtraDataAsync_MoveNext, loadExtraMoveNext);
            }
            ADD_HOOK(LoveWindowModel_SetLoveTopResponse, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveWindowModel", "SetLoveTopResponse", {"*"}));
            ADD_HOOK(LoveAdvPlayerScreenPresenter_EvaluateEndAsync, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveAdvPlayerScreenPresenter",
                    "EvaluateEndAsync", {"*"}));
            ADD_HOOK(LoveTitleScreenModelBase_get_LoveInfos, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveTitleScreenModelBase", "get_LoveInfos"));
            ADD_HOOK(LoveTitleScreenPresenter_MoveLoveCharacterSelectScreen, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveTitleScreenPresenter",
                    "MoveLoveCharacterSelectScreen", {"*"}));
            ADD_HOOK(LoveTitleScreenModel_ctor, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveTitleScreenModel", ".ctor", {"*"}));
            ADD_HOOK(LoveCharacterSelectSnapListCellView_SetAchievementView, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame", "LoveCharacterSelectSnapListCellView",
                    "SetAchievementView", {"*"}));
            ADD_HOOK(LoveAchievementStatusDialogPresenter_ChangeColor, Il2cppUtils::GetMethodPointer(
                    "Assembly-CSharp.dll", "Solis.OutGame",
                    "LoveAchievementStatusDialogPresenter", "ChangeColor", {"*"}));
            ADD_HOOK(LoveAchievementStatusDialogPresenter_SetAchievementStatusListItemModels,
                     Il2cppUtils::GetMethodPointer(
                             "Assembly-CSharp.dll", "Solis.OutGame",
                             "LoveAchievementStatusDialogPresenter",
                             "SetAchievementStatusListItemModels", {"*"}));
        }

        ADD_HOOK(SolisQualityManager_set_TargetFrameRate,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisQualityManager", "set_TargetFrameRate"));
        ADD_HOOK(UniversalRenderPipeline_InitializeCameraData,
                 Il2cppUtils::GetMethodPointer("Unity.RenderPipelines.Universal.Runtime.dll", "UnityEngine.Rendering.Universal",
                                               "UniversalRenderPipeline", "InitializeCameraData",
                                               {"UnityEngine.Camera", "UnityEngine.Rendering.Universal.UniversalAdditionalCameraData", "System.Boolean", "UnityEngine.Rendering.Universal.CameraData&"}));
        ADD_HOOK(ActorShadowPass_UpdateShadowData, Il2cppUtils::GetMethodPointer("vl-unity-srp.Runtime.dll", "VL.Rendering", "ActorShadowPass", "UpdateShadowData"));
        ADD_HOOK(SolisQualityManager_ApplySetting,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisQualityManager", "ApplySetting"));
        ADD_HOOK(SolisQualityManager_SetQuality,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisQualityManager", "SetQuality", {"SolisQualityManager.QualityLevel"}));
        ADD_HOOK(SolisQualityManager_Update,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisQualityManager", "Update"));
        ADD_HOOK(SolisQualityManager_OnInitialize,
                 Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                                               "SolisQualityManager", "OnInitialize"));
        graphicQualityHooksReady = SolisQualityManager_SetQuality_Orig && SolisQualityManager_ApplySetting_Orig &&
                SolisQualityManager_Update_Orig && SolisQualityManager_OnInitialize_Orig &&
                GetGraphicQualityField("<ThreeD>k__BackingField") && GetGraphicQualityField("QualitySettingsLevel");

        ADD_HOOK(Internal_LogException, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.DebugLogHandler::Internal_LogException(System.Exception,UnityEngine.Object)"));
        ADD_HOOK(Internal_Log, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.DebugLogHandler::Internal_Log(UnityEngine.LogType,UnityEngine.LogOption,System.String,UnityEngine.Object)"));

        ADD_HOOK(AudioSource_Play,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "Play"));
        ADD_HOOK(AudioSource_Play_UInt64,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "Play", {"System.UInt64"}));
        ADD_HOOK(AudioSource_PlayDelayed,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "PlayDelayed", {"System.Single"}));
        ADD_HOOK(AudioSource_PlayOneShot,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "PlayOneShot", {"UnityEngine.AudioClip", "System.Single"}));
        ADD_HOOK(AudioSource_set_clip,
                 Il2cppUtils::GetMethodPointer("UnityEngine.AudioModule.dll", "UnityEngine", "AudioSource", "set_clip"));
        // Dual platform
        ADD_HOOK(InternalSetOrientationAsync,
            Il2cppUtils::GetMethodPointer("solis-submodule.Runtime.dll", "Solis.Common",
                "ScreenOrientationControllerBase", "InternalSetOrientationAsync"));

        // Solis.Title.TitlePresenter is the authoritative title-screen signal for the switch button.
        // A missing method only warns; the screen-root probe keeps working as a fallback.
        const auto titleStartAddr = Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Title", "TitlePresenter", "Start");
        if (titleStartAddr) {
            ADD_HOOK(TitlePresenter_Start, titleStartAddr);
        }
        else {
            HoshimiLocal::Log::InfoFmt(
                    "ServerSwitch: TitlePresenter.Start not found; using screen roots only");
        }

        const auto titleMoveOutAddr = Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Title", "TitlePresenter", "MoveOutGameAsync",
                {"System.Threading.CancellationToken"});
        if (titleMoveOutAddr) {
            ADD_HOOK(TitlePresenter_MoveOutGameAsync, titleMoveOutAddr);
        }
        else {
            HoshimiLocal::Log::InfoFmt(
                    "ServerSwitch: TitlePresenter.MoveOutGameAsync not found");
        }

        const auto titleOnDestroyAddr = Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Title", "TitlePresenter", "OnDestroy");
        if (titleOnDestroyAddr) {
            ADD_HOOK(TitlePresenter_OnDestroy, titleOnDestroyAddr);
        }
        else {
            HoshimiLocal::Log::InfoFmt("ServerSwitch: TitlePresenter.OnDestroy not found");
        }

        ADD_HOOK(Unity_set_position_Injected, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.Transform::set_position_Injected(UnityEngine.Vector3&)"));
        ADD_HOOK(Unity_set_rotation_Injected, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.Transform::set_rotation_Injected(UnityEngine.Quaternion&)"));
        ADD_HOOK(Unity_get_fieldOfView, Il2cppUtils::GetMethodPointer("UnityEngine.CoreModule.dll", "UnityEngine",
                                                                      "Camera", "get_fieldOfView"));
        ADD_HOOK(Unity_set_fieldOfView, Il2cppUtils::GetMethodPointer("UnityEngine.CoreModule.dll", "UnityEngine",
                                                                      "Camera", "set_fieldOfView"));
        ADD_HOOK(Unity_set_targetFrameRate, Il2cppUtils::il2cpp_resolve_icall(
                "UnityEngine.Application::set_targetFrameRate(System.Int32)"));
        ADD_HOOK(EndCameraRendering, Il2cppUtils::GetMethodPointer("UnityEngine.CoreModule.dll", "UnityEngine.Rendering",
                                                                     "RenderPipeline", "EndCameraRendering"));

        // Saved logins: capture typed link credentials, detect a successful password login and the
        // sheet itself. Missing methods only warn through ADD_HOOK.
        ADD_HOOK(MigrationMigratePasswordRequest_set_UserId, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Proto.Api", "MigrationMigratePasswordRequest",
                "set_UserId", {"*"}));
        ADD_HOOK(MigrationMigratePasswordRequest_set_Password, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Proto.Api", "MigrationMigratePasswordRequest",
                "set_Password", {"*"}));
        ADD_HOOK(CodeTakeOverActionSheetView_SetEvent, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Account", "CodeTakeOverActionSheetView",
                "SetEvent"));
        // Issue #14: recycled chat-history cards -> set up the title marquee after each data set.
        ADD_HOOK(TalkHistoryBar_SetTalkHistoryData, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.OutGame", "TalkHistoryBar", "SetTalkHistoryData"));
        ADD_HOOK(TalkHistoryBar_SetTelephoneHistoryData, Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.OutGame", "TalkHistoryBar", "SetTelephoneHistoryData"));

        // Fallback capture: the proto setters are tiny and may be inlined away, so snapshot the
        // sheet's own input callbacks as well. They are CLR names, so no arguments are listed.
        const auto sheetUserIdInputAddr = Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Account", "CodeTakeOverActionSheetView",
                "<SetEvent>b__10_0", {"*"});
        if (sheetUserIdInputAddr) {
            ADD_HOOK(CodeTakeOverActionSheetView_b__10_0, sheetUserIdInputAddr);
        }
        else {
            HoshimiLocal::Log::InfoFmt(
                    "SavedLogin: CodeTakeOverActionSheetView.<SetEvent>b__10_0 not found");
        }
        const auto sheetPasswordInputAddr = Il2cppUtils::GetMethodPointer(
                "Assembly-CSharp.dll", "Solis.Common.Account", "CodeTakeOverActionSheetView",
                "<SetEvent>b__10_1", {"*"});
        if (sheetPasswordInputAddr) {
            ADD_HOOK(CodeTakeOverActionSheetView_b__10_1, sheetPasswordInputAddr);
        }
        else {
            HoshimiLocal::Log::InfoFmt(
                    "SavedLogin: CodeTakeOverActionSheetView.<SetEvent>b__10_1 not found");
        }

        // Success fallback: AccountManager's nested Migration class runs MigrateAsync with the
        // onetime token. Resolved through raw il2cpp class walking because it is a nested type.
        void* migrateAsyncAddr = nullptr;
        const auto accountManagerClass = Il2cppUtils::GetClass(
                "Assembly-CSharp.dll", "Solis.Common.Account", "AccountManager");
        if (accountManagerClass && accountManagerClass->address) {
            const auto migrationClass = Il2cppUtils::find_nested_class_from_name(
                    accountManagerClass->address, "Migration");
            if (migrationClass) {
                const auto migrateAsync = Il2cppUtils::il2cpp_class_get_method_from_name(
                        migrationClass, "MigrateAsync", 2);
                if (migrateAsync) {
                    migrateAsyncAddr = reinterpret_cast<void*>(migrateAsync->methodPointer);
                }
            }
        }
        if (migrateAsyncAddr) {
            ADD_HOOK(AccountManagerMigration_MigrateAsync, migrateAsyncAddr);
        }
        else {
            HoshimiLocal::Log::Error(
                    "SavedLogin: AccountManager.Migration.MigrateAsync not found; success hook skipped");
        }

    }
    // 77 2640 5000

    DEFINE_HOOK(int, il2cpp_init, (const char* domain_name)) {
        const auto ret = il2cpp_init_Orig(domain_name);
        // InjectFunctions();

        Log::Info("Waiting for config...");

        while (!Config::isConfigInit) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!Config::enabled) {
            Log::Info("Plugin not enabled");
            return ret;
        }

        Log::Info("Start init plugin...");

        if (Config::lazyInit) {
            UnityResolveProgress::startInit = true;
            UnityResolveProgress::assembliesProgress.total = 2;
            UnityResolveProgress::assembliesProgress.current = 1;
            UnityResolveProgress::classProgress.total = 29;
            UnityResolveProgress::classProgress.current = 0;
        }

        StartInjectFunctions();
        IPCamera::initCameraSettings();

        if (Config::lazyInit) {
            UnityResolveProgress::assembliesProgress.current = 2;
            UnityResolveProgress::classProgress.total = 1;
            UnityResolveProgress::classProgress.current = 0;
        }

        Local::LoadData();
        MasterLocal::LoadData();

        UnityResolveProgress::startInit = false;

        Log::Info("Plugin init finished.");
        return ret;
    }
}


namespace HoshimiLocal::Hook {
    std::string LocalizeNotificationText(std::string text, const std::string& userName) {
        std::string translated;
        if (Local::GetGenericText(text, &translated)) text = std::move(translated);
        return HookMain::ResolveJosa(Config::ReplaceDisplayUserName(std::move(text), userName));
    }

    void Install() {
        const auto hookInstaller = Plugin::GetInstance().GetHookInstaller();

        Log::Info("Installing hook");

        ADD_HOOK(HookMain::il2cpp_init,
            Plugin::GetInstance().GetHookInstaller()->LookupSymbol("il2cpp_init"));

        Log::Info("Hook installed");
    }
}
