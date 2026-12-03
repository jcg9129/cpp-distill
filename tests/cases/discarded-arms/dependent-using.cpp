#define JOIN(a,b) a##b
struct Base { void hidden_hook() {} };
template<class T> struct Derived : T { using T::JOIN(hidden_,hook); };
template<class T> int value() {
  if constexpr(false) { return sizeof(Derived<T>); }
  return 0;
}
int main() { return value<Base>(); }
