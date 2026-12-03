enum E { off, on };
constexpr bool operator!(E) { return false; }
int main() {
  if constexpr(int n=2; off) { int enum_dead_payload = n+41; return enum_dead_payload; }
  return 0;
}
