#pragma once

#include <string>

namespace pkgi {

// Sends a native PlayStation 4 top-left system notification via sceKernelSendNotificationRequest.
// On Linux host builds this logs at debug level as a clean no-op.
void send_ps4_notification(const std::string& message);

} // namespace pkgi
