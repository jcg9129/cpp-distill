int main() {
  if constexpr(true) return 0;
  else { int dead_else_payload = 41; dead_else_payload += 1; return dead_else_payload; }
}
