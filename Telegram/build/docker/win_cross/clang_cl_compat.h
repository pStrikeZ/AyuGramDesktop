#pragma once

#if defined(__clang__) && defined(_MSC_VER)
// range-v3 defines RANGES_EXPECT_UNREACHABLE_RETURN(X) without `return` when
// NDEBUG && _MSC_VER, which clang-cl rejects inside constexpr functions.
#ifndef RANGES_EXPECT_UNREACHABLE_RETURN
#define RANGES_EXPECT_UNREACHABLE_RETURN(RETURN_VALUE) \
    do { return (RETURN_VALUE); } while (false)
#endif

// Match MSVC behavior for Clang nullability qualifiers used by Abseil/WebRTC.
#ifndef _Nonnull
#define _Nonnull
#endif
#ifndef _Nullable
#define _Nullable
#endif
#ifndef _Null_unspecified
#define _Null_unspecified
#endif

// Match MSVC rpl type-erasure to prevent exponential Microsoft ABI name mangling on nested rpl chains.
#ifndef RPL_PRODUCER_TYPE_ERASED_ALWAYS
#define RPL_PRODUCER_TYPE_ERASED_ALWAYS
#endif
#ifndef RPL_CONSUMER_TYPE_ERASED_ALWAYS
#define RPL_CONSUMER_TYPE_ERASED_ALWAYS
#endif

#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wmissing-designated-field-initializers"
#endif
