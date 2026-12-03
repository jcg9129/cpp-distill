int main() {
  if constexpr(false) { int line_dead_payload = 41; return line_dead_payload; } return __LINE__ != 2;
}
