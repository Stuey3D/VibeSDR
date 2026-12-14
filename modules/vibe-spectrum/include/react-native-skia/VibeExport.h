// ★ iOS: Android's prefab exposes the patched react-native-skia's export as <react-native-skia/VibeExport.h>; the iOS pod
//   keeps it in its own cpp/rnskia. One header, reached by the same name on both.
#pragma once
#include "rnskia/VibeExport.h"
