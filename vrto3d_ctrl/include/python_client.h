// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <string_view>

namespace vrto3d {
// Both drivers already normalize the executable basename to lowercase.
// A background Python client must never replace the game's tracked PID.
constexpr bool IsPythonClient(std::string_view name) {
    if (name.size() < 10 || name.substr(0, 6) != "python" ||
        name.substr(name.size() - 4) != ".exe") return false;
    auto suffix = name.substr(6, name.size() - 10);
    if (!suffix.empty() && suffix.front() == 'w') suffix.remove_prefix(1);
    if (suffix.empty() || suffix == "3") return true;
    if (suffix.size() < 3 || suffix.substr(0, 2) != "3.") return false;
    for (char c : suffix.substr(2))
        if (c < '0' || c > '9') return false;
    return true;
}
static_assert(IsPythonClient("python.exe") && IsPythonClient("pythonw.exe"));
static_assert(IsPythonClient("python3.exe") && IsPythonClient("python3.12.exe"));
static_assert(!IsPythonClient("hlvr.exe") && !IsPythonClient("python-game.exe"));
}  // namespace vrto3d
