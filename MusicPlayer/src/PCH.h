#pragma once

// C 标准库
#include <cassert>
#include <cctype>
#include <cerrno>
#include <cfloat>
#include <cinttypes>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>

// C++ 标准库
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// Windows：winsock2 必须在 windows.h 之前，避免 winsock.h 重复定义
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#undef min
#undef max

using namespace std::literals;

// Plugin 元信息由 xmake 生成；不要手写同名 Plugin.h
#include "Plugin.h"

// DKUtil 日志落到 <游戏根目录>\DDModLoader\log\<target>.log
#define PLUGIN_MODE
#define LOG_PATH "DDModLoader\\log\\"
#include "DKUtil/Hook.hpp"
#include "DKUtil/Logger.hpp"
