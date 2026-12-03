int main() {
  if constexpr(false) {int a=1;}
  if constexpr(true) {} else {int b=2;}
  return 0;
}
