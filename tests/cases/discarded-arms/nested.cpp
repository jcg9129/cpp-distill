int main() {
  if constexpr(false) {
    if constexpr(false) { int nested_dead_payload = 30; return nested_dead_payload; }
    else { int other_dead_payload = 40; return other_dead_payload; }
  } else {
    if constexpr(true) return 0;
    else { int live_nested_dead_payload = 50; return live_nested_dead_payload; }
  }
}
