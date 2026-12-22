// CyBryd - nativework.h
//
// Work of the add-ons that depends on the size of a string or of an array. No line callback runs inside a registered
// function: without this, a script would sort, copy or search large arrays out of reach of its limits.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#ifndef CYBRYD_NATIVEWORK_H
#define CYBRYD_NATIVEWORK_H

#include <atomic>
#include <cstddef>

namespace cybryd_as {

/// Given the bytes that were gone through; false once the script that runs on this thread has spent its limits.
typedef bool (*NativeWorkFn)(std::size_t bytes);

inline std::atomic<NativeWorkFn> gNativeWork{nullptr}; ///< set by the runtime

/// Counts work done, or about to be done. False: stop as soon as what is under way is consistent, the script is over.
inline bool countNativeWork(std::size_t bytes)
{
	static thread_local std::size_t pending = 0;
	pending += bytes;
	if( pending < 4096 )
		return true;
	const std::size_t all = pending;
	pending = 0;
	const NativeWorkFn fn = gNativeWork.load(std::memory_order_relaxed);
	return fn == nullptr || fn(all);
}

} // namespace cybryd_as

#endif
