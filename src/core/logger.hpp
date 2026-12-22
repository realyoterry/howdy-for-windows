#pragma once
#include <string>

namespace winhowdy::log {

void SetVerbose(bool enabled);
bool IsVerbose();
void Info(const std::string& msg);
void Error(const std::string& msg);

} // namespace winhowdy::log
