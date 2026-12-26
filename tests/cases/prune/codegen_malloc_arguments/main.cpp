// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>
void my_free(void* p) { std::free(p); }
template<class T> struct Pool {
#if defined(__GNUC__)
  [[gnu::noinline]] __attribute__((malloc(my_free)))
#endif
  T* fresh() { return static_cast<T*>(std::malloc(sizeof(T))); }
};
int unused() { return 1; }
int main() { Pool<int> pool; my_free(pool.fresh()); }
