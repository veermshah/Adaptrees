// Compat.h
// Tiny compatibility shim so the project builds on toolchains without
// <string_view> (e.g., MinGW GCC 6.x), while remaining standard C++17/20
// on modern compilers.

#pragma once

#if __has_include(<string_view>)
  #include <string_view>
#elif __has_include(<experimental/string_view>)
  #include <experimental/string_view>
  namespace std {
      using string_view = std::experimental::string_view;
  }
#else
  #error "No <string_view> available"
#endif
