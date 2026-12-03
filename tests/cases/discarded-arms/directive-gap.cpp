template<bool B> int f() {
  if constexpr(B)
#define B false
  { int directive_dead_payload = 41; directive_dead_payload += 1; return directive_dead_payload; }
#undef B
  return 0;
}
int main() { return f<false>(); }
