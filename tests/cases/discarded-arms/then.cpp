int main() {
  if constexpr(false) { int dead_then_payload = 41; dead_then_payload += 1; return dead_then_payload; }
  else return 0;
}
