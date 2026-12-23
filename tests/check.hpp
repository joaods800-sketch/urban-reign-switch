// tests/check.hpp
#pragma once
#include <cstdio>

namespace urtest {
inline int& fails() {
  static int f = 0;
  return f;
}
}  // namespace urtest

#define CHECK(c)                                                                \
  do {                                                                          \
    if (!(c)) {                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK falhou: %s\n", __FILE__, __LINE__, #c); \
      ++urtest::fails();                                                        \
    }                                                                           \
  } while (0)

#define TEST_RESULT() (urtest::fails() ? 1 : 0)
