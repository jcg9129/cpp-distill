int main() {
  if constexpr(false) { int chain_dead_payload = 12; return chain_dead_payload; }
  else if constexpr(true) return 0;
  else if constexpr(false) { int chain_tail_payload = 22; return chain_tail_payload; }
  else { int chain_other_payload = 23; return chain_other_payload; }
}
