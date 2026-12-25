#include "pkgi/core/ps4_notify.hpp"

#include "pkgi/core/logger.hpp"

#include <cstdio>
#include <cstring>

#if defined(__PS4__)
#include <orbis/libkernel.h>
#endif

namespace pkgi {

void send_ps4_notification(const std::string& message) {
    if (message.empty()) return;
#if defined(__PS4__)
    OrbisNotificationRequest req{};
    req.type = NotificationRequest;
    req.reqId = 0;
    req.priority = 0;
    req.msgId = 0;
    req.targetId = -1;
    req.userId = -1;
    req.useIconImageUri = 1;
    std::snprintf(req.message, sizeof(req.message), "%s", message.c_str());
    std::snprintf(req.iconUri, sizeof(req.iconUri), "cxml://psnotification/tex_icon_system");
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
#else
    Logger::instance().debug("Notify", message);
#endif
}

} // namespace pkgi
