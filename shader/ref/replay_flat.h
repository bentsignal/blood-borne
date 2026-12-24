// SPDX-License-Identifier: GPL-2.0-or-later
// Only for replay.cpp's copy of flatten_extended_userdata_pass.cpp: takes the recorded words.
#pragma once
#include "shader_recompiler/info.h"
void BbReplayFlat(Shader::Info& info);
#define RefreshFlatBuf() srt_info, BbReplayFlat(program.info)
