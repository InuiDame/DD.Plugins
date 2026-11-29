#pragma once
#include "common.h"

namespace dds {
namespace render {

bool Init();
void OnSwap();          // called from the SDL_GL_SwapWindow detour
bool Ready();

// Path of the loaded DDShield.ini (used by config persistence).
void SetConfigPath(const std::wstring& path);

} // namespace render
} // namespace dds
