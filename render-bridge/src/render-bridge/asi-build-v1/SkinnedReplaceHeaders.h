// Headers for SkinnedReplace.inc (included at file scope by ObjectsWhole.inc).
#pragma once
#include <objbase.h>
#include <wincodec.h>
#include <atomic>
#include <cstdarg>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <string>
#include <algorithm>
#include <unordered_map>
#include <vector>
// xxHash (BSD 2-Clause, copied unchanged from the renderer tree src/util/xxHash/xxhash.h):
// Remix keys a texture by XXH3-64 of its uploaded mip 0, so the bridge can log the key a
// replacement's uploaded albedo gets.
#pragma warning(push, 0)
#define XXH_INLINE_ALL
#include "xxhash.h"
#pragma warning(pop)
