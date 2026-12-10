#pragma once
#include <windows.h>

#include "../common/protocol.h"
#include "store.h"

namespace howdy {
// Handles one request on the admin pipe (clients are SYSTEM or elevated Administrators, enforced by the pipe DACL).
void HandleAdminRequest(HANDLE pipe, const proto::Message& msg, Store& store);
}  // namespace howdy
