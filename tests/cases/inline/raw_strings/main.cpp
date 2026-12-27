// SPDX-License-Identifier: GPL-3.0-or-later
const char* a=R"tag(
#include "x.h"
#line 99 "fake"
# 98 "also-fake" 1 3
)tag";
const char8_t* b=u8R"(
#include "x.h"
)";
const wchar_t* c=LR"x(
#include "x.h"
)x";
const char16_t* d=uR"(
#include "x.h"
)";
const char32_t* e=UR"(
#include "x.h"
)";
// GCC 10 rejects unspliced newlines in directives, even inside raw literals:
// https://github.com/gcc-mirror/gcc/blob/releases/gcc-10.3.0/libcpp/lex.c#L1884-L1896
// Splice the directive's physical lines; the raw literal still spans lines and
// contains an include-looking line that the inliner must leave untouched.
#define MACRO_RAW R"(first\
#include "missing.h"\
last)" " suffix"
const char* macro_raw=MACRO_RAW;
int main(){return a[0]!='\n' || macro_raw[0]!='f';}
