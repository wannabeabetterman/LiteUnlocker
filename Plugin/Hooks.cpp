// Hooks.cpp —— FPS 解锁 + FOV 修改 的核心实现
// 7.3 CN/OS — FufuLauncher.UnlockerIsland @ 4955579 (AGPL-3.0)
#include <Windows.h>
#include <ctime>
#include <iostream>
#include <string>
#include <type_traits>
#include <atomic>
#include <algorithm>

#include "MinHook.h"
#include "Game73.h"
#include <cmath>
#include "Config.h"
#include "Hooks.h"

// il2cpp 字符串不透明类型：只作为指针传递，不需要其内部结构
struct Il2CppString;

namespace Hooks {

    // ===== 原函数指针类型 =====
    typedef int32_t (WINAPI* tGetFrameCount)();         // 游戏读取当前帧计数
    typedef void (WINAPI* tSetFrameCount)(int);      // 游戏设置目标帧率
    typedef void (WINAPI* tChangeFov)(void*, float); // 游戏设置摄像机 FOV
    typedef void (WINAPI* tSetSyncCount)(int32_t);      // 关闭垂直同步

    // ===== 队伍界面相关（移除切换动画）=====
    typedef bool (WINAPI* tOpenTeam)(void*, void*);

    // ===== UI 对象操作（隐藏 UID 等）=====
    typedef Il2CppString* (WINAPI* tFindString)(const char*);  // 按路径找字符串对象
    typedef void* (WINAPI* tFindGameObject)(Il2CppString*);    // 按路径找 UI 对象
    typedef void (WINAPI* tSetActive)(void*, bool);           // 设置对象显示/隐藏

    // ===== 视觉效果（关雾 / 关角色淡出）=====
    typedef __int64 (*tDisplayFog)(__int64, __int64);               // 显示场景雾效
    typedef void (WINAPI* tPlayerPerspective)(void*, float, void*); // 角色透视/淡出
    typedef bool (WINAPI* tEventCamera)(void*, void*);               // 大招等事件镜头

    // 雾效数据缓冲（16字节对齐，防 SSE 指令崩溃）
    struct SafeFogBuffer {
        __declspec(align(16)) uint8_t data[64];
        uint8_t padding[192];
    };

    // ===== 随身合成台 =====
    typedef void (WINAPI* tCraftEntry)(void*);                    // 游戏原本打开合成台的入口（被hook）
    typedef bool (WINAPI* tCraftPartner)(Il2CppString*, void*, void*, void*, void*); // 直接打开合成界面

    // ===== 原函数地址（由 MinHook 在安装 hook 时填入）=====
    // 注意：这些必须是普通裸指针，因为 MH_CreateHook 的第三参数要求 void**，
    // MinHook 会把原始函数地址直接写到这里。不能用 std::atomic 包装（布局不符）。
    static tGetFrameCount o_GetFrameCount = nullptr;
    static tSetFrameCount o_SetFrameCount = nullptr;
    static tChangeFov     o_ChangeFov     = nullptr;
    static tSetSyncCount  o_SetSyncCount  = nullptr;

    static tOpenTeam       o_OpenTeam      = nullptr;

    // UI 对象操作：只扫描拿地址（隐藏 UID 用，不 hook）
    static tFindString     p_FindString     = nullptr;
    static tFindGameObject p_FindGameObject = nullptr;
    static tSetActive      p_SetActive      = nullptr;

    // 视觉效果：DisplayFog / PlayerPerspective 都被 hook（o_ 存原始地址）
    static tDisplayFog         o_DisplayFog         = nullptr;
    static tPlayerPerspective  o_PlayerPerspective  = nullptr;
    static tEventCamera        o_EventCamera        = nullptr;
    static SafeFogBuffer       g_FogBuf = { 0 };

    // 随身合成台：CraftEntry 被 hook（o_ 存原始地址），CraftPartner 只扫描拿地址（p_）
    using tCheckCanEnter = bool (WINAPI*)();
    static tCheckCanEnter p_CheckCanEnter = nullptr;
    static tCraftEntry  o_CraftEntry  = nullptr;
    static tCraftPartner p_CraftPartner = nullptr;
    // 热键请求标志：热键线程置 true，主循环检测到后执行并清零（跨线程转发，避免 UI 跨线程崩溃）
    static std::atomic<bool> g_RequestCraft{ false };

    // 游戏主循环是否已就绪（ChangeFOV 第一次被调用即代表游戏跑起来了）
    static volatile bool g_GameUpdateInit = false;

    // 特征码诊断结果收集（Init 时逐个填入）
    static std::vector<DiagResult> g_Diagnostics;

    const std::vector<DiagResult>& GetDiagnostics() { return g_Diagnostics; }

    // 辅助：记录一条诊断结果
    static void RecordDiag(const char* name, const char* feature, bool ok, const char* note) {
        g_Diagnostics.push_back({ name, feature, ok, note });
    }

    // FOV 平滑过渡用的"当前实际生效值"。
    // 改变 cfg.fov_value 后，g_CurrentFov 每帧朝它逼近一点，实现丝滑过渡。
    static float g_CurrentFov = 45.0f;

    // 合成界面 UI 标识（原仓库 GameStrings::SynthesisPage）
    static const char* SYNTHESIS_PAGE = "SynthesisPage";

    // 屏幕上 UID 水印的 UI 路径（原仓库 GameStrings::UIDPathWatermark）
    static const char* UID_PATH_WATERMARK = "/BetaWatermarkCanvas(Clone)/Panel/TxtUID";

    // hk_ChangeFov 会把 ChangeFov 当作主循环调用隐藏 UID / 随身合成逻辑；
    // 函数实现在后面，所以这里先做前置声明。
    static void UpdateHideUID();
    static bool DoOpenCraft();

    // SEH 保护下调用原函数，防止目标地址无效时整个崩掉
    template <typename Fn, typename... Args>
    static auto SafeInvoke(Fn fn, Args&&... args) -> decltype(fn(args...)) {
        // 仅对函数指针做空指针检查（lambda/仿函数总是可调用的，无法用 ! 判空）
        if constexpr (std::is_pointer_v<Fn> || std::is_member_pointer_v<Fn>) {
            if (!fn) return (decltype(fn(args...)))0;
        }
        __try {
            return fn(std::forward<Args>(args)...);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return (decltype(fn(args...)))0;
        }
    }

    // =========================================================
    //  反检测 Hook：GetFrameCount
    // =========================================================
    // 游戏读取目标帧率时，按配置返回标准档位。
    int32_t WINAPI hk_GetFrameCount() {
        if (!o_GetFrameCount) return 60;
        int32_t ret = 60;
        SafeInvoke([&] { ret = o_GetFrameCount(); });

        // 与原仓库当前版本一致：按配置返回标准档位，避免帧率检测弹窗。
        auto& cfg = Config::Get();
        if (!cfg.enable_fps_clamp) return ret;
        if (ret >= 60) return 60;
        if (ret >= 45) return 45;
        if (ret >= 30) return 30;
        return ret;
    }

    // =========================================================
    //  FOV + FPS 主 Hook：ChangeFov
    // =========================================================
    // 这个函数游戏每帧都会调用，原作者把它当主循环用。
    // 我们精简后：在这里做"设置目标帧率"和"改写 FOV 值"两件事。
    void WINAPI hk_ChangeFov(void* __this, float value) {
        g_GameUpdateInit = true;
        auto& cfg = Config::Get();

        // 主循环：定期隐藏 UID 水印（函数内部有 2 秒节流）
        UpdateHideUID();

        // 随身合成台（路径A执行端）：检测热键线程设置的标志，在游戏主线程执行打开合成
        if (g_RequestCraft.exchange(false)) {
            if (cfg.enable_redirect_craft_override && SafeInvoke(p_CheckCanEnter)) {
                DoOpenCraft();
            }
        }

        // --- FPS 解锁 ---
        // 关闭垂直同步（否则显示器刷新率会卡住帧率上限）
        if (cfg.enable_vsync_override) {
            if (o_SetSyncCount) SafeInvoke(o_SetSyncCount, 0);
        }

        // 把游戏的目标帧率设成用户期望值（如 120/144/240）
        if (cfg.enable_fps_override) {
            if (o_SetFrameCount) SafeInvoke(o_SetFrameCount, cfg.selected_fps);
        }

        // --- FOV 修改（带平滑过渡）---
        // 仅在 value>30 时覆盖，避免影响过场动画等特殊镜头
        bool pass_check = !cfg.enable_fov_limit_check || (value > 30.0f);
        if (pass_check && cfg.enable_fov_override) {
            // 平滑过渡：g_CurrentFov 每帧朝目标值靠近 speed 比例
            // speed=0 时不过渡（保持原值），speed>=1 时立即到达（等同原版瞬切）
            if (cfg.fov_transition_speed <= 0.0f) {
                g_CurrentFov = cfg.fov_value;          // 不过渡，直接锁定
            } else {
                if (cfg.fov_transition_speed >= 1.0f) {
                    g_CurrentFov = cfg.fov_value;      // 立即到达
                } else {
                    // 线性插值：当前值 += (目标 - 当前) * 比例
                    g_CurrentFov += (cfg.fov_value - g_CurrentFov) * cfg.fov_transition_speed;
                }
            }
            value = g_CurrentFov;
        } else {
            // 当前是特殊镜头（过场/配队特写等），FOV 没被覆盖。
            // 把插值基准对齐到游戏当前值，避免回到正常镜头时从一个错误值开始过渡。
            g_CurrentFov = value;
        }

        // 调用原始函数，传入（可能已被改写的）value
        SafeInvoke(o_ChangeFov, __this, value);
    }

    // =========================================================
    //  移除队伍切换动画 Hook：OpenTeam
    // =========================================================
    // 游戏打开队伍界面时本会播放一段"角色展示"过渡动画。
    bool WINAPI hk_OpenTeam(void* iterator, void* method)
    {
        using namespace Game73::Team;
        auto orig = o_OpenTeam;
        if (!orig) return false;
        // The native completion path discards the request unless the in-level page
        // is ready. A Paimon menu transition can take several coroutine resumes.
        // Keep the native wait until that transition finishes, then skip the rest.
        float* duration = nullptr;
        float saved = 0;
        __try
        {
            if (iterator && Config::Get().enable_remove_team_anim)
            {
                auto* owner = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(iterator) + IteratorOwner);
                const int state = *reinterpret_cast<int*>(static_cast<uint8_t*>(iterator) + IteratorState);
                if (owner && state == 1 &&
                    *reinterpret_cast<int*>(owner + PageTransition.Get()) == 0 &&
                    *reinterpret_cast<int*>(owner + PageState.Get()) == PageReady)
                {
                    auto* field = reinterpret_cast<float*>(owner + LoadingDuration.Get());
                    const float elapsed = *reinterpret_cast<float*>(owner + LoadingElapsed.Get());
                    if (std::isfinite(*field) && *field >= 0 && std::isfinite(elapsed) && elapsed >= 0)
                    {
                        saved = *field;
                        duration = field;
                        *duration = 0;
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { duration = nullptr; }
        bool result = false;
        __try { result = orig(iterator, method); }
        __finally { if (duration) *duration = saved; }
        return result;
    }

    // =========================================================
    //  隐藏 UID 水印（直播/截图隐私保护）
    // =========================================================
    // 找到屏幕右上角 UID 水印的 UI 对象，将其隐藏。
    // 只改本地显示，服务器侧真实 UID 不变，联机队友仍能看到正确 UID。
    // 非 hook，靠主循环定期轮询调用（节流 2 秒一次，避免每帧查找）。
    static float g_LastHideUidCheck = 0.0f;
    void UpdateHideUID() {
        if (!Config::Get().hide_uid) return;
        if (!p_FindString || !p_FindGameObject || !p_SetActive) return;

        // 节流：每 2 秒检查一次（原仓库同样的设计）
        float now = (float)clock() / CLOCKS_PER_SEC;
        if (now - g_LastHideUidCheck < 2.0f) return;
        g_LastHideUidCheck = now;

        SafeInvoke([&] {
            auto strObj = p_FindString(UID_PATH_WATERMARK);
            if (strObj) {
                void* obj = p_FindGameObject(strObj);
                if (obj) {
                    p_SetActive(obj, false);   // 隐藏该 UI 对象
                }
            }
        });
    }

    // =========================================================
    //  关闭场景雾效 Hook：DisplayFog
    // =========================================================
    // 雾效函数接收一个雾参数结构指针(a2)。开启后把参数复制到安全缓冲，
    // 将首字节(雾开关标志)置 0，再用改造后的参数调用原函数，达到关雾效果。
    __int64 hk_DisplayFog(__int64 a1, __int64 a2) {
        if (Config::Get().disable_fog && a2) {
            __int64 ret = 0;
            SafeInvoke([&] {
                memset(&g_FogBuf, 0, sizeof(g_FogBuf));
                memcpy(g_FogBuf.data, (void*)a2, 64);
                g_FogBuf.data[0] = 0;   // 关闭雾标志
                if (o_DisplayFog) ret = o_DisplayFog(a1, reinterpret_cast<__int64>(g_FogBuf.data));
            });
            return ret;
        }
        return o_DisplayFog ? SafeInvoke(o_DisplayFog, a1, a2) : 0;
    }

    // =========================================================
    //  关闭角色淡出 Hook：PlayerPerspective
    // =========================================================
    // 角色透视函数的第二个参数(a2)控制透明度(0~1)。
    // 开启后强制设为 1.0（完全不透明），消除摄像机贴脸时角色变半透明的效果。
    void WINAPI hk_PlayerPerspective(void* a1, float a2, void* a3) {
        if (Config::Get().disable_character_fade) {
            a2 = 1.0f;
        }
        SafeInvoke(o_PlayerPerspective, a1, a2, a3);
    }

    // =========================================================
    //  关闭大招特写镜头 Hook：EventCamera
    // =========================================================
    // 返回 true 表示事件镜头已处理，但不调用游戏原函数，因此角色动作、
    // 伤害和特效保持不变，镜头不会切换到大招特写。
    bool WINAPI hk_EventCamera(void* a, void* b) {
        if (Config::Get().disable_event_camera_move) return true;
        return o_EventCamera ? SafeInvoke(o_EventCamera, a, b) : true;
    }

    // =========================================================
    //  随身合成台
    // =========================================================
    // 核心动作：找到"合成页面"UI标识，调用 CraftPartner 直接打开合成界面。
    // 路径A（热键）和路径B（拦截合成台）共用此逻辑。
    static bool DoOpenCraft() {
        if (!p_FindString || !p_CraftPartner) return false;
        auto page = SafeInvoke(p_FindString, SYNTHESIS_PAGE);
        return page && SafeInvoke(p_CraftPartner, page, nullptr, nullptr, nullptr, nullptr);
    }

    // 打开失败时保留游戏原本的合成台交互。
    void WINAPI hk_CraftEntry(void* self) {
        if (Config::Get().enable_redirect_craft_override && DoOpenCraft()) return;
        SafeInvoke(o_CraftEntry, self);
    }

    // 路径A：热键线程调用此函数设置标志（不直接执行，避免跨线程 UI 操作崩溃）
    void RequestOpenCraft() { g_RequestCraft.store(true); }

    // =========================================================
    //  初始化：扫描 + 安装 hook
    // =========================================================
    bool Init() {
        std::cout << "[Unlocker] 开始初始化 Hooks...\n";
        if (!Game73::SelectImage()) {
            std::cout << "[Unlocker] Unsupported client, expected 7.3 CN/OS\n";
            return false;
        }
        if (MH_Initialize() != MH_OK) {
            std::cout << "[Unlocker] [ERR] MH_Initialize 失败\n";
            return false;
        }

        auto install = [](const Game73::Site& site, auto hook, auto& original) {
            auto target = site.Resolve();
            return target && MH_CreateHook(target, reinterpret_cast<void*>(hook),
                reinterpret_cast<void**>(&original)) == MH_OK;
        };

        o_SetFrameCount = reinterpret_cast<tSetFrameCount>(Game73::SetFrameCount.Resolve());
        o_SetSyncCount = reinterpret_cast<tSetSyncCount>(Game73::SetSyncCount.Resolve());
        p_FindString = reinterpret_cast<tFindString>(Game73::StringNew.Resolve());
        p_FindGameObject = reinterpret_cast<tFindGameObject>(Game73::FindGameObject.Resolve());
        p_SetActive = reinterpret_cast<tSetActive>(Game73::SetActive.Resolve());

        const bool changeFovHookCreated = install(Game73::ChangeFOV, hk_ChangeFov, o_ChangeFov);
        if (!changeFovHookCreated) {
            MH_Uninitialize();
            return false;
        }
        p_CheckCanEnter = reinterpret_cast<tCheckCanEnter>(Game73::CheckCanEnter.Resolve());
        p_CraftPartner = reinterpret_cast<tCraftPartner>(Game73::CraftPartner.Resolve());
        const bool craftEntryHookCreated = p_FindString && p_CraftPartner &&
            install(Game73::CraftEntry, hk_CraftEntry, o_CraftEntry);
        const bool timers = Game73::TeamTimers.Resolve() != nullptr;
        const bool ready = Game73::TeamReady.Resolve() != nullptr;
        const bool openTeamHookCreated = timers && ready && install(Game73::OpenTeam, hk_OpenTeam, o_OpenTeam);
        const bool displayFogHookCreated = install(Game73::DisplayFog, hk_DisplayFog, o_DisplayFog);
        const bool playerPerspectiveHookCreated = install(Game73::PlayerPerspective, hk_PlayerPerspective, o_PlayerPerspective);
        const bool eventCameraHookCreated = install(Game73::EventCamera, hk_EventCamera, o_EventCamera);
        // 一次性启用所有已创建的 hook
        MH_STATUS enableStatus = MH_EnableHook(MH_ALL_HOOKS);
        bool hooksEnabled = enableStatus == MH_OK;
        std::cout << (hooksEnabled ? "[Unlocker] [OK] " : "[Unlocker] [ERR] ")
                  << "启用 Hooks: " << MH_StatusToString(enableStatus) << "\n";

        // 收集诊断结果：Hook 项必须同时创建成功且整体启用成功。
        g_Diagnostics.clear();
        RecordDiag("GetFrameCount", "帧率回读", false, "7.3 未适配");
        RecordDiag("SetFrameCount",    "FPS解锁",         o_SetFrameCount != nullptr, "7.3 RVA");
        RecordDiag("ChangeFOV",        "FOV修改",         changeFovHookCreated && hooksEnabled, "7.3 RVA");
        RecordDiag("SetSyncCount",     "FPS解锁(关VSync)", o_SetSyncCount != nullptr,  "7.3 RVA");
        RecordDiag("OpenTeam",         "移除队伍动画",     openTeamHookCreated && hooksEnabled, "7.3 RVA");
        RecordDiag("TeamTimers", "移除队伍动画", timers, "7.3 RVA");
        RecordDiag("TeamReady", "移除队伍动画", ready, "7.3 RVA");
        RecordDiag("FindString",       "隐藏UID",         p_FindString != nullptr,    "7.3 RVA");
        RecordDiag("FindGameObject",   "隐藏UID",         p_FindGameObject != nullptr,"7.3 RVA");
        RecordDiag("SetActive",        "隐藏UID",         p_SetActive != nullptr,     "7.3 RVA");
        RecordDiag("DisplayFog",       "关闭场景雾效",     displayFogHookCreated && hooksEnabled, "7.3 RVA");
        RecordDiag("PlayerPerspective","关闭角色半透明",   playerPerspectiveHookCreated && hooksEnabled, "7.3 RVA");
        RecordDiag("EventCamera",     "关闭大招特写镜头", eventCameraHookCreated && hooksEnabled, "7.3 RVA");
        RecordDiag("CheckCanEnter", "合成台热键", p_CheckCanEnter != nullptr, "7.3 RVA");
        RecordDiag("CraftPartner", "随身合成台", p_FindString && p_CraftPartner, "7.3 RVA");
        RecordDiag("CraftEntry", "随身合成台", craftEntryHookCreated && hooksEnabled, "7.3 RVA");
        if (!hooksEnabled) MH_Uninitialize();
        return hooksEnabled;
    }

    void Uninit() {
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
    }

    bool IsGameUpdateInit() { return g_GameUpdateInit; }

} // namespace Hooks
