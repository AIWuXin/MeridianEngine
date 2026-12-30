#pragma once
#include <cstdio>
#include <cstdlib>

#define CHECK(...) do { if (!(__VA_ARGS__)) { \
    std::fprintf(stderr, "%s:%d check failed: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
    std::abort(); } } while (false)

#define THROWS_AS(type, ...) do { bool caught_ = false; \
    try { static_cast<void>(__VA_ARGS__); } catch (const type&) { caught_ = true; } \
    CHECK(caught_); } while (false)
