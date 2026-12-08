// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/downloads/ayu_download_settings.h"

#include "ayu/ayu_settings.h"

namespace Ayu::Downloads {

bool AccelerateEnabled() {
	return AyuSettings::getInstance().accelerateFileDownloads();
}

} // namespace Ayu::Downloads
