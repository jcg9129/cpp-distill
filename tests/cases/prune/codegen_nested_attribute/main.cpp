// SPDX-License-Identifier: GPL-3.0-or-later
void release(void*) {}
__attribute__((aligned(sizeof(
  []() __attribute__((malloc(release))) -> int { return 0; }
)))) char live;
int main() { return live; }
