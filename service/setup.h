#pragma once

#include <string>

namespace openremote {

// What the installer (windows/OpenRemote.wxs) needs besides copying files. It carries this program along and runs it with
// the rights of the user, before the files of a new version are written and before those of a removed one are deleted.

// The running OpenRemote says goodbye and ends, wherever it was started from: only one can run, and the new one is to be it.
// Whatever else runs from `dir` ends as well.
int CloseApp(const std::wstring& dir, const std::wstring& profile);

// Start with Windows, and with an administrator's consent the system service and the firewall rule, if they are for `dir`
int CleanUp(const std::wstring& dir, bool may_ask);
int CleanUpAsAdmin(const std::wstring& dir);

int UninstallService(); // main.cpp

} // namespace openremote
