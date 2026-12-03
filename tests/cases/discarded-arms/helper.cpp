void dead_helper() {}
int main() {
  if constexpr(false) dead_helper();
  if constexpr(false) dead_helper();
  return 0;
}
