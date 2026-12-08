// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

namespace Ayu::Downloads {

// A plain-bool interface on purpose: the storage translation units are
// already close to the compiler memory limit with their PCH, and pulling
// in ayu_settings.h there drags the whole JSON stack along.
[[nodiscard]] bool AccelerateEnabled();

} // namespace Ayu::Downloads
