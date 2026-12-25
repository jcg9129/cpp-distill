// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <cstdlib>
[[gnu::noinline]] int unused_noinline() { return 1; }
__attribute__((noinline)) int unused_gnu_noinline() { return 2; }
[[gnu::cold]] int unused_cold() { return 3; }
__attribute__((cold)) int unused_gnu_cold() { return 4; }
[[gnu::flatten]] int unused_flatten() { return 5; }
__attribute__((flatten)) int unused_gnu_flatten() { return 6; }
[[gnu::malloc]] void* unused_malloc() { return std::malloc(1); }
__attribute__((malloc)) void* unused_gnu_malloc() { return std::malloc(2); }
[[gnu::noinline, gnu::cold]] int unused_combined() { return 7; }
[[gnu::noinline]] int used_noinline(int x) { return x + 1; }
__attribute__((cold)) int used_cold(int x) { return x * 2; }
[[gnu::flatten]] int used_flatten(int x) { return used_noinline(x) + 3; }
__attribute__((malloc)) int* used_malloc() { return static_cast<int*>(std::malloc(sizeof(int))); }
template<class T> struct Pool {
  T value{};
#if defined(__GNUC__)
  [[gnu::noinline, gnu::cold]]
#endif
  constexpr void grow(T x) { value += x; }
#if defined(__GNUC__)
  [[gnu::noinline, gnu::malloc]]
#endif
  T* fresh() { return static_cast<T*>(std::malloc(sizeof(T))); }
  [[gnu::noinline, gnu::cold]] T dormant() { return value; }
  __attribute__((flatten)) T idle() { return value; }
};
int main() {
  Pool<int> pool;
  pool.grow(used_cold(used_flatten(1)));
  int* p = used_malloc();
  int* q = pool.fresh();
  *p = pool.value; *q = 1;
  std::printf("%d\n", *p + *q);
  std::free(p); std::free(q);
}
