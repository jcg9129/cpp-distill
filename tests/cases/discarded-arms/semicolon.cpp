int main() {
  if constexpr(false) return 42 /* dead statement with a separately written terminator */
    ;
  else return 0;
}
