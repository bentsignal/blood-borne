// The original's doors for net_tests/handler.blood.
#include "ref.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#define private public
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/user_settings.h"
#undef private
#include "core/emulator_settings.h"
using namespace Libraries::Np;

static std::mutex g_heard_mutex;
static std::string g_heard;

/// Who the player is, from the environment, which the original reads only once.
void ref_user() {
    User &user = *UserManagement.GetUserByID(1);
    const auto text = [](const char *name) { const char *v = std::getenv(name); return std::string(v ? v : ""); };
    user.shadnet_npid = text("BB_SHADNET_NPID");
    user.shadnet_password = text("BB_SHADNET_PASSWORD");
    user.shadnet_enabled = !user.shadnet_npid.empty();
    user.shadnet_token = text("BB_SHADNET_TOKEN");
}

/// Signs in with what the environment says now, as if the program had just begun.
REF void ref_handler_start() {
    static const s32 once = NpHandler::GetInstance().RegisterStateCallback(
        [](s32 user, NpManager::OrbisNpState state) {
            std::lock_guard lock(g_heard_mutex);
            g_heard += std::to_string(user) + " " + std::to_string(u32(state)) + "\n";
        },
        nullptr);
    (void)once;
    ref_user();
    EmulatorSettings.SetShadNetSessionDisabled(false);
    NpHandler::GetInstance().Initialize();
}
REF void ref_handler_stop() { NpHandler::GetInstance().Shutdown(); }
/// What the other files of the original can ask, and what they were told since the last time.
REF u64 ref_handler_text(char *to, u64 room) {
    const auto &h = NpHandler::GetInstance();
    std::string s = "on " + std::to_string(EmulatorSettings.IsShadNetEnabled()) + "\n";
    for (s32 user : {1, 0, 2}) {
        const OrbisNpId id = h.GetNpId(user);
        s += "user " + std::to_string(user) + " in " + std::to_string(h.IsPsnSignedIn(user)) + " account " + std::to_string(h.GetAccountId(user)) +
             " bearer '" + h.GetBearerToken(user) + "' id '" + std::string(id.handle.data, strnlen(id.handle.data, 16)) + "'\n";
    }
    for (const char *name : {"Tester", "tester", "Nobody"}) {
        OrbisNpOnlineId id{};
        std::memcpy(id.data, name, 6);
        s += std::string(name) + " is " + std::to_string(h.GetUserIdByOnlineId(id)) + "\n";
    }
    std::lock_guard lock(g_heard_mutex);
    s += "told\n" + g_heard;
    g_heard.clear();
    std::memcpy(to, s.data(), std::min<u64>(s.size(), room));
    return std::min<u64>(s.size(), room);
}
