// UpdateCheck.h - asks GitHub whether a newer release is out. Never downloads.
//
// The repository is public, so the releases API answers without a token. The
// one request is a GET of the latest release; what comes back is compared with
// this copy's own version resource, which is what the release workflow stamps.
#pragma once

#include <windows.h>

#include <string>

namespace ee {

// The release's page on GitHub, where its download is.
std::wstring ReleasePage(const std::wstring& tag);

// Checks on a thread of its own and returns at once. When the latest release is
// newer than this copy, |window| is posted |message| with a heap-allocated
// std::wstring of its tag in lParam, which the receiver deletes. Otherwise
// nothing is posted: up to date, offline and GitHub saying no all come to the
// same thing here, which is that there is nothing to tell anyone. The log says
// which it was.
void CheckForUpdateAsync(HWND window, UINT message);

}  // namespace ee
