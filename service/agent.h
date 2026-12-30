#pragma once

namespace openremote {

constexpr wchar_t kSasEventName[] = L"Global\\OpenRemoteSasRequest";

// Runs as SYSTEM in the user's session, started by the service: input and picture for the app, see secure_desktop.h
int RunAgent();

} // namespace openremote
