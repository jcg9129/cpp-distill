// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/result.h"
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace distill {
enum class TokenKind { identifier, number, literal, header, punctuation };
struct Token {
  TokenKind kind;
  std::string text; // Spliced spelling (raw contents restored), including delimiters.
  std::size_t begin, end, line; // Original byte offsets [begin,end), physical line.
};
// Directive end includes its terminating logical newline (or EOF).
struct Directive { std::string name; std::vector<Token> tokens; std::size_t begin, end; };
struct LogicalLine {
  std::size_t begin, end, firstLine, lastLine;
  std::string text; // Splices removed; CRLF and all other bytes retained.
  std::vector<Token> tokens;
  std::optional<Directive> directive;
};
struct Comment { std::size_t begin, end; };
struct ScanResult { std::vector<Comment> comments; std::vector<LogicalLine> lines; std::vector<Token> identifiers; };
// Lenient ordinary literals end at newline. Raw-token newlines stay inside their
// logical line; block-comment newlines do too. Raw contents retain splices.
// %: at directive position is deliberately unsupported (an error).
Result<ScanResult> scanDirectives(std::string_view bytes);

namespace detail {
// Internal, non-owning scan for -E comparison. Views borrow bytes. The lexical
// core is shared with scanDirectives; this mode omits comments, identifier
// duplicates, line text and directive operand copies. Inputs needing phase-2
// splicing or raw-string CRLF normalization return an error so the caller can
// use the owning scan instead. These errors are never user diagnostics.
struct TokenView { std::string_view text; std::size_t line; };
struct DirectiveView { std::string_view name; };
struct LogicalLineView {
  std::size_t begin, end, firstLine, lastLine;
  std::size_t firstToken = 0, tokenCount = 0;
  std::optional<DirectiveView> directive;
};
struct ScanViews {
  std::vector<LogicalLineView> lines;
  std::vector<TokenView> tokens;
  std::span<const TokenView> tokensFor(const LogicalLineView& line) const {
    return std::span(tokens).subspan(line.firstToken, line.tokenCount);
  }
};
Result<ScanViews> scanDirectiveViews(std::string_view bytes);
} // namespace detail
} // namespace distill
