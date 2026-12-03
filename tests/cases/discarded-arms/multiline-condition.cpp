int main() {
  if constexpr(false ||
               false) { int multiline_dead_payload = 12; return multiline_dead_payload; }
  return 0;
}
