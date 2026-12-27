// SPDX-License-Identifier: GPL-3.0-or-later
// GCC 10's A16/A19 gate is closed; A18 has an independent refusal.
#include <cstdio>
template<class T> struct X {
  X() {}
  X(int) requires(sizeof(T) == 0) { std::puts("unreachable constructor"); }
};
template<class T> int f() {
  if constexpr(sizeof(T) > 0) return 7;
  else return 9;
}
int main() { X<bool> x; (void)x; std::printf("%d\n", f<int>()); }
