#pragma once

// 离线单测不加载 DLL、不依赖 DKUtil；这里提供 Rules.cpp 需要的最小环境。
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#define INFO(...) ((void)0)
#define WARN(...) ((void)0)
