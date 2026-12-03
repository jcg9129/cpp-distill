template<bool B> auto value() {
  if constexpr(B) { int dependent_dead_payload = 41; dependent_dead_payload += 1; return dependent_dead_payload; }
  else return 0.0;
}
int main() { return value<false>(); }
