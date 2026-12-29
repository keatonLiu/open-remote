#pragma once

#ifndef OPENREMOTE_BUILD_NUMBER
#define OPENREMOTE_BUILD_NUMBER 0
#endif

#ifndef OPENREMOTE_GIT_COMMIT
#define OPENREMOTE_GIT_COMMIT "local"
#endif

#define OPENREMOTE_STR_IMPL(x) #x
#define OPENREMOTE_STR(x) OPENREMOTE_STR_IMPL(x)

namespace openremote {

inline constexpr int kOpenRemoteBuildNumber = OPENREMOTE_BUILD_NUMBER;
inline constexpr const char* kOpenRemoteVersion = "1.2." OPENREMOTE_STR(OPENREMOTE_BUILD_NUMBER);
inline constexpr const char* kOpenRemoteGitCommit = OPENREMOTE_GIT_COMMIT;
inline constexpr const char* kOpenRemoteUpdateManifestUrl =
    "https://github.com/keatonLiu/open-remote/releases/download/latest/version.json";
inline constexpr const char* kOpenRemoteReleasesPageUrl =
    "https://github.com/keatonLiu/open-remote/releases/tag/latest";

} // namespace openremote
