/* MSVC defines __SANITIZE_ADDRESS__. clang-cl reports ASan as a feature.
 * Stack switching and stack copying must agree about the active runtime. */
#ifndef PG_ASAN_ENABLED_H
#define PG_ASAN_ENABLED_H
#if defined(__SANITIZE_ADDRESS__)
#define PG_ASAN_ENABLED 1
#elif defined(__clang__)
#define PG_ASAN_ENABLED __has_feature(address_sanitizer)
#else
#define PG_ASAN_ENABLED 0
#endif
#endif
