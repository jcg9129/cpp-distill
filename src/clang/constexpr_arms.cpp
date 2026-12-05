// SPDX-License-Identifier: GPL-3.0-or-later
#include "clang/constexpr_arms.h"
#include "core/prune/extract.h"
#include "core/names/adl.h"
#include "core/names/library_operations.h"
#include "core/names/portable_traits.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprConcepts.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/DeclFriend.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/TypeLoc.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Sema/Sema.h"
#include "clang/Sema/Template.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <compare>
#include <cstdlib>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace distill {
namespace {
using namespace clang;
const CXXRecordDecl* constructorPattern(const CXXRecordDecl*);
const Decl* pattern(const Decl* d) {
  // Parameter defaults can be visited under a TemplateDecl, outside its body.
  // Keep their nodes tied to the written owning declaration.
  if (const auto* t = dyn_cast_or_null<FunctionTemplateDecl>(d)) {
    while (const auto* written = t->getInstantiatedFromMemberTemplate()) t = written;
    d = t->getTemplatedDecl();
  } else if (const auto* t = dyn_cast_or_null<TemplateDecl>(d)) d = t->getTemplatedDecl();
  if (const auto* parameter = dyn_cast_or_null<ParmVarDecl>(d)) {
    if (const auto* owner = dyn_cast<FunctionDecl>(parameter->getDeclContext())) {
      const auto* written = cast<FunctionDecl>(pattern(owner));
      if (parameter->getFunctionScopeIndex() < written->getNumParams())
        d = written->getParamDecl(parameter->getFunctionScopeIndex());
    }
  } else if (const auto* field = dyn_cast_or_null<FieldDecl>(d)) {
    const auto* owner = field->getParent();
    const auto* written = cast<CXXRecordDecl>(pattern(owner))->getDefinition();
    if (written && written->getCanonicalDecl() != owner->getCanonicalDecl()) {
      // Instantiated fields have no getTemplateInstantiationPattern API.
      // Their order, including unnamed variant fields, is fixed by the pattern.
      unsigned index = 0;
      for (const auto* f : owner->fields()) { if (f == field) break; ++index; }
      for (const auto* f : written->fields()) if (index-- == 0) { d = f; break; }
    }
  }
  if (const auto* f = dyn_cast_or_null<FunctionDecl>(d)) {
    if (auto* p = f->getTemplateInstantiationPattern()) d = p;
    if (const auto* t = cast<FunctionDecl>(d)->getDescribedFunctionTemplate()) {
      while (const auto* written = t->getInstantiatedFromMemberTemplate()) t = written;
      d = t->getTemplatedDecl();
    }
  } else if (const auto* r = dyn_cast_or_null<CXXRecordDecl>(d)) {
    if (auto* p = r->getTemplateInstantiationPattern()) d = p;
  } else if (const auto* v = dyn_cast_or_null<VarDecl>(d)) {
    if (auto* p = v->getTemplateInstantiationPattern()) d = p;
  }
  return d ? d->getCanonicalDecl() : nullptr;
}
struct Instance {
  IfStmt* stmt;
  std::vector<const Decl*> contexts;
  int value = -1;
};
struct Site {
  const TemplateSpecializationType* alias = nullptr;
  std::vector<TemplateArgumentLoc> arguments;
  std::map<unsigned,std::vector<const Expr*>> deduced;
  std::vector<const Decl*> contexts;
  bool deductionUnavailable = false, currentSpecialization = false;
};
// One syntactic class template argument deduction attempt (§4.7 D3g CTAD
// rule, D3h conditions 4/5). Arguments are the written source arguments, never
// a selected constructor's AST arguments after default insertion. A braced
// initializer accepts its element count and 1 (initializer-list phase).
// Anything not understood fails closed through `unsupported`: no provenance,
// unknown arity.
struct CtadAttempt {
  DeducedTemplateSpecializationTypeLoc placeholder;
  std::vector<const Expr*> args;
  bool braced = false;
  std::string unsupported;
  const void* node = nullptr;
  SourceRange range;
  QualType deduced;
  std::vector<const Decl*> contexts;
  std::set<unsigned> arities() const {
    std::set<unsigned> counts{static_cast<unsigned>(args.size())};
    if (braced) counts.insert(1);
    return counts;
  }
};
// Accepted argument counts of a guide or constructor: required parameters
// after defaults up to all parameters; a function parameter pack or C varargs
// is unbounded. Defaults on any redeclaration count.
struct Arity {
  unsigned min = 0, max = 0;
  bool unbounded = false;
  bool accepts(unsigned n) const { return n >= min && (unbounded || n <= max); }
};
Arity arity(const FunctionDecl* f) {
  Arity r;
  r.min = ~0u;
  for (const auto* redecl : f->redecls()) {
    unsigned required = 0, all = 0;
    for (const auto* p : redecl->parameters()) {
      if (p->isParameterPack()) { r.unbounded = true; continue; }
      ++all;
      if (!p->hasDefaultArg() && !p->hasUninstantiatedDefaultArg() && !p->hasUnparsedDefaultArg() && !p->hasInheritedDefaultArg()) required = all;
    }
    r.min = std::min(r.min,required); r.max = std::max(r.max,all);
    if (redecl->isVariadic()) r.unbounded = true;
  }
  if (r.min == ~0u) r.min = 0;
  return r;
}
DeducedTemplateSpecializationTypeLoc placeholderLoc(const TypeSourceInfo* info) {
  if (!info) return {};
  TypeLoc l = info->getTypeLoc();
  for (;;) {
    l = l.getUnqualifiedLoc();
    if (auto p = l.getAs<ParenTypeLoc>(); !p.isNull()) { l = p.getInnerLoc(); continue; }
    break;
  }
  return l.getAs<DeducedTemplateSpecializationTypeLoc>();
}
const Expr* fullExpression(const Expr* e) {
  while (e) {
    if (const auto* f = dyn_cast<FullExpr>(e)) e = f->getSubExpr();
    else if (const auto* b = dyn_cast<CXXBindTemporaryExpr>(e)) e = b->getSubExpr();
    else break;
  }
  return e;
}
void listArguments(const InitListExpr* list, CtadAttempt& c) {
  if (const auto* syntactic = list->getSyntacticForm()) list = syntactic;
  c.braced = true;
  for (const auto* item : list->inits()) {
    if (isa<DesignatedInitExpr>(item)) c.unsupported = "designated initializer";
    c.args.push_back(item);
  }
}
void constructArguments(const CXXConstructExpr* e, CtadAttempt& c) {
  c.braced = e->isListInitialization();
  for (const auto* arg : e->arguments()) {
    if (isa<CXXDefaultArgExpr>(arg)) break;
    c.args.push_back(arg);
  }
  // A std::initializer_list constructor receives one synthesized list.
  if (c.braced && c.args.size() == 1)
    if (const auto* list = dyn_cast<CXXStdInitializerListExpr>(fullExpression(c.args[0])->IgnoreImplicit())) {
      c.args.clear();
      const auto* inner = list->getSubExpr()->IgnoreImplicit();
      if (const auto* items = dyn_cast<InitListExpr>(inner)) listArguments(items,c);
      else c.unsupported = "initializer-list arguments";
    }
}
// Source arguments of a parenthesized, braced or copy initializer.
void initializerArguments(const Expr* init, CtadAttempt& c) {
  init = fullExpression(init);
  if (!init) return;
  if (const auto* p = dyn_cast<ParenListExpr>(init)) for (const auto* x : p->exprs()) c.args.push_back(x);
  else if (const auto* p = dyn_cast<CXXParenListInitExpr>(init)) for (const auto* x : p->getUserSpecifiedInitExprs()) c.args.push_back(x);
  else if (const auto* l = dyn_cast<InitListExpr>(init)) listArguments(l,c);
  else if (const auto* inner = init->IgnoreImplicit(); inner->getStmtClass() == Stmt::CXXConstructExprClass)
    constructArguments(cast<CXXConstructExpr>(inner),c);
  else c.args.push_back(init);
}
void finishAttempt(CtadAttempt& c) {
  for (const auto* arg : c.args) if (isa<PackExpansionExpr>(arg)) c.unsupported = "pack expansion";
}
// The attempt owned by a declaration or expression, if its written type is a
// class template placeholder.
std::optional<CtadAttempt> ctadAttempt(const Decl* d) {
  const auto* v = dyn_cast<VarDecl>(d);
  if (!v || isa<ParmVarDecl>(v)) return {};
  CtadAttempt c; c.placeholder = placeholderLoc(v->getTypeSourceInfo());
  if (c.placeholder.isNull()) return {};
  c.node = v; c.range = v->getSourceRange(); c.deduced = v->getType();
  // for (C c : r) deduces from *begin, which has no written argument.
  if (v->isCXXForRangeDecl()) c.unsupported = "range-for declaration";
  else initializerArguments(v->getInit(),c);
  finishAttempt(c);
  return c;
}
std::optional<CtadAttempt> ctadAttempt(const Expr* e) {
  CtadAttempt c; c.node = e; c.range = e->getSourceRange(); c.deduced = e->getType();
  if (const auto* functional = dyn_cast<CXXFunctionalCastExpr>(e)) {
    c.placeholder = placeholderLoc(functional->getTypeInfoAsWritten());
    if (c.placeholder.isNull()) return {};
    const auto* sub = fullExpression(functional->getSubExpr());
    if (const auto* l = dyn_cast<InitListExpr>(sub)) listArguments(l,c);
    else if (sub->getStmtClass() == Stmt::CXXConstructExprClass) constructArguments(cast<CXXConstructExpr>(sub),c);
    else c.args.push_back(sub);
    if (functional->isListInitialization()) c.braced = true;
  } else if (const auto* t = dyn_cast<CXXTemporaryObjectExpr>(e)) {
    c.placeholder = placeholderLoc(t->getTypeSourceInfo());
    if (c.placeholder.isNull()) return {};
    constructArguments(t,c);
  } else if (const auto* u = dyn_cast<CXXUnresolvedConstructExpr>(e)) {
    c.placeholder = placeholderLoc(u->getTypeSourceInfo());
    if (c.placeholder.isNull()) return {};
    c.braced = u->isListInitialization();
    if (c.braced && u->getNumArgs() == 1 && isa<InitListExpr>(u->getArg(0))) listArguments(cast<InitListExpr>(u->getArg(0)),c);
    else for (const auto* arg : u->arguments()) c.args.push_back(arg);
  } else if (const auto* n = dyn_cast<CXXNewExpr>(e)) {
    c.placeholder = placeholderLoc(n->getAllocatedTypeSourceInfo());
    if (c.placeholder.isNull()) return {};
    c.deduced = n->getAllocatedType();
    if (n->isArray()) c.unsupported = "array new";
    else if (n->getInitializationStyle() != CXXNewInitializationStyle::None) initializerArguments(n->getInitializer(),c);
    if (n->getInitializationStyle() == CXXNewInitializationStyle::Braces) c.braced = true;
  } else return {};
  finishAttempt(c);
  return c;
}
// Function specifications are independent of the body: a later call can use
// a previously unused default or exception/constraint specification.
struct Node {
  const Decl* decl = nullptr;
  bool specification = false;
  auto operator<=>(const Node&) const = default;
};
struct Analysis;
bool opaqueTrait(const Analysis&, const Decl*);
struct Analysis {
  PruningModel& model;
  ASTContext& ast;
  SourceManager& sm;
  const std::vector<EditRange>& macros;
  std::map<std::size_t,std::vector<Instance>> groups;
  std::map<const Decl*,std::vector<Site>> sites;
  std::set<const Decl*> classDeductions;
  // Part A (§4.7 D3g CTAD rule): every recognized attempt, by the deduced
  // specialization and by its owning declaration or expression. Placeholders
  // without a recognized attempt make their specialization (or, if none was
  // deduced, their class template) unaccounted.
  std::vector<CtadAttempt> ctad;
  std::map<const Decl*,std::vector<std::size_t>> ctadSites;
  std::map<const void*,std::size_t> ctadNodes;
  std::set<const void*> ctadMatched;
  std::map<const void*,std::pair<const TemplateDecl*,QualType>> ctadPlaceholders;
  std::set<const Decl*> ctadUnaccounted;
  std::map<const Decl*,std::vector<const CXXDeductionGuideDecl*>> usedGuides;
  // Lambda-expressions written outside default arguments, default member
  // initializers, template heads, alias templates and unevaluated operands.
  std::set<const LambdaExpr*> admittedLambdas, excludedLambdas;
  std::set<const ClassTemplateDecl*> specializedClasses;
  // Class templates with an explicit specialization of any member (variable,
  // function, class, enum or member template) for some specialization, in the
  // whole TU (§4.7 per-member argument rule: such a class is never
  // position-restricted).
  std::set<const ClassTemplateDecl*> memberSpecialized;
  // dep(M) per pattern member and the recursion guard, shared by every
  // classifier of this analysis (§4.7 per-member argument rule).
  std::map<const Decl*,std::optional<std::set<unsigned>>> memberDependence;
  std::set<const Decl*> memberActive;
  std::map<Node,std::vector<Node>> edges;
  std::set<const FunctionDecl*> activeBodies;
  unsigned statementDepth = 0;
  std::map<const FunctionDecl*,unsigned> functionStatementDepth;
  std::multiset<const CXXRecordDecl*> fixedQualifiers;
  // Null parents are direct system-use seeds. Discovery order is also BFS
  // order, so ties never depend on declaration pointer ordering.
  std::map<Node,Node> system;
  std::vector<Node> systemOrder;
  std::set<const CXXRecordDecl*> records;
  std::vector<const CXXRecordDecl*> recordOrder;
  std::set<const Type*> recordTypes;
  std::set<const CXXRecordDecl*> associatedRecords;
  std::vector<const CXXRecordDecl*> associatedOrder;
  std::vector<const FunctionDecl*> functions;
  std::set<const DeclContext*> associatedNamespaces;
  const std::set<std::string,std::less<>> adlNames;
  std::set<std::string,std::less<>> opaqueTraitNames;
  mutable std::map<const Decl*,bool> opaqueTraits;
  // A20 requirement-bounded operations (§1.3, §4.7 System use). Only D3g/D3i
  // analyses set bounded; D3h and D3j keep every S1/S2 seed. Every R edge is
  // logged per class (not only the first) so each one is attributed.
  bool bounded = false;
  struct Root {
    const Decl* referenced = nullptr; // the non-user declaration user code named
    const LibraryOperation* row = nullptr;
    std::string entity, failure;
  };
  struct DependentRoot { Root root; std::vector<Node> contexts; bool constraint = false; };
  enum class EdgeKind { root, system, closure, unattributed };
  struct RecordEdge {
    EdgeKind kind = EdgeKind::unattributed;
    const Decl* owner = nullptr;          // innermost system declaration (system edges)
    const CXXRecordDecl* from = nullptr;  // closure source
    auto operator<=>(const RecordEdge&) const = default;
  };
  enum class SeedKind { member, friendFunction, namespaceTemplate };
  struct Deferred {
    const Decl* seed = nullptr;            // argument of seed()
    const FunctionDecl* function = nullptr;
    const CXXRecordDecl* owner = nullptr;  // concrete R class or ADL-associated class
    const DeclContext* ns = nullptr;
    SeedKind kind = SeedKind::member;
  };
  std::map<const CXXRecordDecl*,std::vector<Root>> roots;
  std::vector<DependentRoot> dependentRoots;
  std::string globalFull;
  std::set<const CXXRecordDecl*> userSpecializations;
  std::map<const CXXRecordDecl*,const FunctionDecl*> resultClasses;
  // User functions the parse's library calls (the parse-side tripwire).
  std::vector<const FunctionDecl*> observed;
  std::map<const CXXRecordDecl*,std::set<RecordEdge>> recordEdges;
  std::vector<std::vector<const CXXRecordDecl*>*> typeCollectors;
  std::map<const Type*,std::vector<const CXXRecordDecl*>> typeClasses;
  const CXXRecordDecl* closureFrom = nullptr;
  const Decl* edgeOwner = nullptr;
  bool rootEdge = false;
  const CXXRecordDecl* assocSource = nullptr;
  std::map<const CXXRecordDecl*,std::set<const CXXRecordDecl*>> recordAssociations;
  std::map<const DeclContext*,std::set<const CXXRecordDecl*>> namespaceAssociations;
  std::vector<Deferred> deferred;
  std::set<Node> withheld, released;
  bool logEdges() const { return bounded || tracing; }
  void logEdge(const CXXRecordDecl* d) {
    if (!logEdges()) return;
    RecordEdge e;
    if (closureFrom) { e.kind = EdgeKind::closure; e.from = closureFrom; }
    else if (edgeOwner) { e.kind = EdgeKind::system; e.owner = edgeOwner->getCanonicalDecl(); }
    else if (rootEdge) e.kind = EdgeKind::root;
    for (auto* c : typeCollectors) c->push_back(d);
    if (recordEdges[d].insert(e).second && tracing && recordEdges[d].size() > 1) {
      std::ostringstream out;
      out << "R-edge class=" << std::quoted(traceName(d)) << " kind=" <<
        (e.kind == EdgeKind::closure ? "closure" : e.kind == EdgeKind::system ? "system" : e.kind == EdgeKind::root ? "root" : "unattributed");
      if (e.from) out << " from=" << std::quoted(traceName(e.from));
      if (e.owner) out << " system=" << std::quoted(traceName(e.owner)) << " at=" << std::quoted(traceLocation(e.owner->getLocation()));
      model.discardedArmsTrace.push_back(out.str());
    }
  }
  // Defer a body seed (S1/S2) until O(C) is known; the default path seeds now.
  void bodySeed(const Decl* d, const FunctionDecl* f, const CXXRecordDecl* owner, const DeclContext* ns, SeedKind kind) {
    if (!bounded) { seed(d); return; }
    if (!d || !user(d->getLocation())) return;
    deferred.push_back({d,f,owner,ns,kind});
  }
  // Under A20 a withheld member template keeps its specification seeds.
  void specificationSeeds(const FunctionDecl* f) {
    if (!bounded || !f || !user(f->getLocation())) return;
    seed(f,true);
    for (unsigned i = 0; i < f->getNumParams(); ++i) {
      const auto* p = f->getParamDecl(i);
      if (p->hasDefaultArg() || p->hasUninstantiatedDefaultArg()) seed(p);
    }
  }
  // Diagnostic state is deliberately separate from every discovery set/cache.
  struct TraceOrigin {
    const Decl* declaration = nullptr;
    clang::SourceLocation location;
    std::string kind = "element type";
    const CXXRecordDecl* from = nullptr;
    const char* seedRelation = "member";
    const Decl* target = nullptr;
  } traceOrigin;
  bool tracing = false;
  bool opaqueSystemUse = false;
  struct ClassUse { const Decl* target; Node source; bool current; };
  std::vector<ClassUse> classUses;
  bool constrainedAnalysis = false;
  std::set<std::size_t> currentClassSites;
  bool currentSpecialization(QualType type, const std::vector<const Decl*>& contexts) const {
    for (const auto* context : contexts) if (const auto* owner = dyn_cast<CXXRecordDecl>(context))
      if (ast.hasSameType(type,ast.getCanonicalTagType(owner))) return true;
    return false;
  }
  void classUse(QualType type, const std::vector<const Decl*>& contexts) {
    if (!constrainedAnalysis || type.isNull()) return;
    const auto* record = type->getAsCXXRecordDecl();
    const Decl* target = record ? constructorPattern(record) : nullptr;
    if (!target) if (const auto* spec = type->getAs<TemplateSpecializationType>())
      if (const auto* t = dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl())) target = constructorPattern(t->getTemplatedDecl());
    if (!target || !user(target->getLocation())) return;
    const bool current = currentSpecialization(type,contexts);
    for (const auto* context : contexts)
      if (user(context->getLocation()) && isa<NamedDecl>(context) && !isa<NamespaceDecl>(context)) {
        const auto* f = dyn_cast<FunctionDecl>(context);
        classUses.push_back({target,{pattern(context),f && !activeBodies.contains(f)},current});
      }
  }
  std::map<const CXXRecordDecl*,std::size_t> traceRecords;
  std::map<const CXXRecordDecl*,TraceOrigin> traceReasons;
  std::map<const CXXRecordDecl*,const CXXRecordDecl*> traceAssociated;
  std::map<const DeclContext*,const CXXRecordDecl*> traceNamespaces;
  struct TraceScope {
    Analysis& a;
    TraceOrigin saved;
    TraceScope(Analysis& analysis, TraceOrigin origin) : a(analysis), saved(a.traceOrigin) {
      if (a.tracing) a.traceOrigin = std::move(origin);
    }
    ~TraceScope() { if (a.tracing) a.traceOrigin = std::move(saved); }
  };
  std::string traceLocation(clang::SourceLocation l) const {
    if (l.isInvalid()) return "<implicit>:0";
    l = sm.getExpansionLoc(l);
    const auto line = sm.getSpellingLineNumber(l);
    if (user(l) && !sm.isInSystemHeader(l) && line && line <= model.lineMap.size() && model.lineMap[line-1]) {
      const auto& original = *model.lineMap[line-1];
      return original.file + ":" + std::to_string(original.line);
    }
    const auto presumed = sm.getPresumedLoc(l);
    return presumed.isValid() ? std::string(presumed.getFilename()) + ":" + std::to_string(presumed.getLine()) : "<implicit>:0";
  }
  std::string traceName(const Decl* d) const {
    if (const auto* named = dyn_cast_or_null<NamedDecl>(d)) {
      PrintingPolicy policy(ast.getLangOpts());
      std::string name;
      llvm::raw_string_ostream out(name);
      named->getNameForDiagnostic(out,policy,true);
      return name;
    }
    return d ? d->getDeclKindName() : "<no declaration>";
  }
  std::string traceNode(Node n) const {
    return traceName(n.decl) + " " + traceLocation(n.decl->getLocation()) + (n.specification ? " [specification]" : " [body/initializer]");
  }
  void traceSeed(Node key, const Decl* concrete) {
    if (!tracing) return;
    std::ostringstream out;
    out << "seed " << std::quoted(traceNode(key));
    auto* from = traceOrigin.from;
    // Direct system references can seed a member before closeRecords visits R.
    if (!from) for (auto* d = concrete; d; d = dyn_cast_or_null<Decl>(d->getDeclContext()))
      if (const auto* r = dyn_cast<CXXRecordDecl>(d); r && traceRecords.contains(r->getCanonicalDecl())) {
        from = r->getCanonicalDecl(); break;
      }
    if (from) out << " R=" << traceRecords.at(from) << " class=" << std::quoted(traceName(from))
                  << " via=" << std::quoted(traceOrigin.from ? traceOrigin.seedRelation : "direct system reference");
    if (!traceOrigin.from) out << " direct=" << std::quoted(traceName(traceOrigin.declaration)) << " at=" << std::quoted(traceLocation(traceOrigin.location));
    model.discardedArmsTrace.push_back(out.str());
  }
  static const DeclContext* enclosingNamespace(const DeclContext* context) {
    while (context && (!context->isFileContext() || context->isInlineNamespace())) context = context->getParent();
    return context ? context->getPrimaryContext() : nullptr;
  }
  void associate(const DeclContext* context) {
    if (const auto* ns = enclosingNamespace(context)) {
      associatedNamespaces.insert(ns);
      if (bounded) namespaceAssociations[ns].insert(assocSource);
      if (tracing && traceOrigin.from) traceNamespaces.emplace(ns,traceOrigin.from);
    }
  }
  Analysis(PruningModel& m, CompilerInstance& c, const std::vector<EditRange>& invocations)
    : model(m), ast(c.getASTContext()), sm(c.getSourceManager()), macros(invocations),
      adlNames(embeddedAdlRegistry().names(m.dialect)) {
    const auto dialect = m.dialect.starts_with("gnu++") ? "c++" + m.dialect.substr(5) : m.dialect;
    for (const auto& row : embeddedPortableTraits().entries)
      if (row.dialect == dialect && row.verification == "verified" &&
          (row.classifier == "category" || row.classifier == "identity" || row.classifier == "base" ||
           row.classifier == "transform" || row.classifier == "opaque")) opaqueTraitNames.insert(row.name);
    const auto* value = std::getenv("DISTILL_D3G_TRACE");
    tracing = value && std::string_view(value) == "1";
  }
  void seed(const Decl* d, bool specification = false) {
    if (d && user(d->getLocation())) {
      Node key{pattern(d),specification};
      if (system.emplace(key,Node{}).second) { systemOrder.push_back(key); traceSeed(key,d); }
    }
  }
  void record(const CXXRecordDecl* d) {
    if (opaqueSystemUse) return;
    if (d && user(d->getLocation())) {
      // A dependent closure in a function pattern is not a concrete object
      // exposed to the library. Its instantiated closure is visited separately.
      if (d->isLambda() && d->isDependentContext()) return;
      d = d->getCanonicalDecl();
      logEdge(d);
      if (records.insert(d).second) {
        recordOrder.push_back(d);
        if (tracing) {
          const auto id = recordOrder.size()-1;
          traceRecords.emplace(d,id);
          auto root = traceOrigin;
          if (root.from) root = traceReasons.at(root.from);
          traceReasons.emplace(d,root);
          std::ostringstream out;
          out << "R " << id << " class=" << std::quoted(traceName(d)) << " at=" << std::quoted(traceLocation(d->getLocation()))
              << " kind=" << std::quoted(traceOrigin.kind);
          if (traceOrigin.from) out << " from=" << traceRecords.at(traceOrigin.from) << " from-class=" << std::quoted(traceName(traceOrigin.from));
          out << " declaration=" << std::quoted(traceName(traceOrigin.declaration)) << " reference=" << std::quoted(traceLocation(traceOrigin.location))
              << " system=" << std::quoted(traceName(root.declaration)) << " system-reference=" << std::quoted(traceLocation(root.location));
          if (traceOrigin.target) out << " target=" << std::quoted(traceName(traceOrigin.target)) << " target-at=" << std::quoted(traceLocation(traceOrigin.target->getLocation()));
          model.discardedArmsTrace.push_back(out.str());
        }
      }
    }
  }
  bool functionTemplate(const FunctionDecl* f) const {
    return f->getPrimaryTemplate() || f->getDescribedFunctionTemplate() ||
      cast<FunctionDecl>(pattern(f))->getDescribedFunctionTemplate();
  }
  bool adlSeed(const FunctionDecl* f) const {
    // A6 bounds library ADL hooks, independently of member-template seeds.
    return f->isOverloadedOperator() || adlNames.contains(f->getNameAsString());
  }
  static bool comparisonOperator(OverloadedOperatorKind k) {
    return k == OO_EqualEqual || k == OO_ExclaimEqual || k == OO_Less || k == OO_Greater ||
        k == OO_LessEqual || k == OO_GreaterEqual || k == OO_Spaceship;
  }
  void systemReference(const Decl* d) {
    if (!d || opaqueSystemUse) return;
    auto source = traceOrigin; source.target = d;
    TraceScope origin(*this,std::move(source));
    // Expression types can expose a class even when no written TypeLoc does
    // (for example the return type of a non-template callback).
    if (const auto* value = dyn_cast<ValueDecl>(d)) typeRecords(value->getType());
    // R is a set of concrete classes, separate from the template-level seeds.
    for (auto* owner = d; owner; owner = dyn_cast_or_null<Decl>(owner->getDeclContext()))
      if (const auto* r = dyn_cast<CXXRecordDecl>(owner)) { record(r); break; }
    if (const auto* f = dyn_cast<FunctionDecl>(d)) {
      // A20: the library uses what a user function returns to it (a proxy).
      if (bounded && user(f->getLocation())) if (const auto* r = ast.getCanonicalType(f->getReturnType().getNonReferenceType())->getAsCXXRecordDecl(); r && user(r->getLocation()) &&
          !(isa<CXXMethodDecl>(f) && cast<CXXMethodDecl>(f)->getParent()->getCanonicalDecl() == r->getCanonicalDecl() &&
            !comparisonOperator(f->getOverloadedOperator()) && f->getOverloadedOperator() != OO_Call))
        resultClasses.emplace(r->getCanonicalDecl(),f);
      if (bounded && user(f->getLocation())) observed.push_back(f);
      seed(f,true);
      if (functionTemplate(f)) seed(f); // S1; an instantiated non-template is fixed.
    } else if (isa<ClassTemplateDecl,VarTemplateDecl,VarTemplateSpecializationDecl>(d)) seed(d); // S3
  }
  bool user(clang::SourceLocation l) const { return l.isValid() && sm.isWrittenInMainFile(sm.getExpansionLoc(l)); }
  std::size_t offset(clang::SourceLocation l) const { return sm.getFileOffset(sm.getExpansionLoc(l)); }
  std::optional<EditRange> range(SourceRange r) const {
    if (!user(r.getBegin()) || !user(r.getEnd())) return {};
    auto end = Lexer::getLocForEndOfToken(sm.getExpansionLoc(r.getEnd()),0,sm,ast.getLangOpts());
    if (!end.isValid()) return {};
    const EditRange result{offset(r.getBegin()),offset(end)};
    if (result.begin >= result.end || result.end > model.text.size()) return {};
    return result;
  }
  bool macro(clang::SourceLocation l) const {
    // Clang represents the split closing tokens in A<B<C>> as expansion
    // locations too. Only a real macro expansion taints written provenance.
    for (unsigned i = 0; l.isMacroID() && i < 64; ++i) {
      const auto r = sm.getImmediateExpansionRange(l);
      if (r.isTokenRange()) return true;
      l = r.getBegin();
    }
    return l.isMacroID();
  }
  bool macro(SourceRange r) const { return macro(r.getBegin()) || macro(r.getEnd()); }
  bool crosses(EditRange r) const {
    for (const auto& ranges : {macros,model.sourceDirectives})
      for (auto x : ranges) if (r.begin < x.end && x.begin < r.end) return true;
    return false;
  }
  void edge(Node from, Node to) {
    if (from == to) return;
    auto& targets = edges[from];
    if (std::find(targets.begin(),targets.end(),to) == targets.end()) targets.push_back(to);
  }
  bool completedBody(const FunctionDecl* f) const {
    if (functionTemplate(f) || f->isDependentContext()) return false;
    // getBody/hasBody alone can expose a pattern. isDefined's default excludes
    // pending friend definitions; require a body on the actual definition too.
    const auto* definition = f->getDefinition();
    return definition && !definition->isDependentContext() &&
      !definition->instantiationIsPending() && !definition->willHaveBody() &&
      !definition->isLateTemplateParsed() && definition->doesThisDeclarationHaveABody();
  }
  void reference(const Decl* target, const std::vector<const Decl*>& contexts, bool fromSystem, bool typeReference = false, bool exact = false) {
    if (!target) return;
    if (const auto* shadow = dyn_cast<UsingShadowDecl>(target)) target = shadow->getTargetDecl();
    if (fromSystem) systemReference(target);
    if (const auto* t = dyn_cast<TemplateDecl>(target)) target = t->getTemplatedDecl();
    if (!target || !user(target->getLocation()) || !isa<NamedDecl>(target) || isa<NamespaceDecl>(target)) return;
    // A non-template member's self type has already been formed. In
    // particular an implicit copy/move signature must not turn its S2 seed
    // into a seed for every body of the enclosing class template. A different
    // specialization still has a different concrete record and keeps its edge.
    if (typeReference) if (const auto* r = dyn_cast<CXXRecordDecl>(target)) {
      // A qualifier naming the completed callee's concrete class must not
      // bypass the body cutoff by reaching that class's whole pattern.
      if (fixedQualifiers.contains(r->getCanonicalDecl())) return;
      for (auto it = contexts.rbegin(); it != contexts.rend(); ++it)
        if (const auto* f = dyn_cast<FunctionDecl>(*it)) {
          if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && !functionTemplate(m) &&
              r->getCanonicalDecl() == m->getParent()->getCanonicalDecl()) return;
          break;
        }
    }
    const auto* key = pattern(target);
    const auto* function = dyn_cast<FunctionDecl>(target);
    const bool cutoff = exact && function && completedBody(function);
    // Do not promote a reached member to its class. A class reference from a
    // seed still reaches the whole class, including all its dormant edges.
    for (auto* source : contexts) if (user(source->getLocation()) && isa<NamedDecl>(source) && !isa<NamespaceDecl>(source)) {
      const auto* f = dyn_cast<FunctionDecl>(source);
      const bool specification = f && !activeBodies.contains(f);
      // Signature types close R, but do not expose all bodies of those types
      // through an otherwise completed function. Types inside default/spec
      // expressions still contribute their ordinary reference edges.
      if (typeReference && specification && statementDepth == functionStatementDepth[f]) continue;
      Node from{pattern(source),specification};
      if (function) edge(from,{key,true});
      if (!cutoff) edge(from,{key});
    }
  }

  std::string systemReason(Node node) const {
    while (system.at(node).decl) node = system.at(node);
    const auto* d = node.decl;
    const auto* named = cast<NamedDecl>(d);
    const auto line = sm.getSpellingLineNumber(sm.getExpansionLoc(d->getLocation()));
    std::string location;
    if (line && line <= model.lineMap.size() && model.lineMap[line-1]) {
      const auto& original = *model.lineMap[line-1];
      location = original.file + ":" + std::to_string(original.line);
    } else location = sm.getFilename(d->getLocation()).str() + ":" + std::to_string(line);
    return "system instantiation via " + named->getQualifiedNameAsString() + " " + location;
  }
  std::string systemReason(const Decl* d) const { return systemReason(Node{d}); }
  void typeRecords(QualType t) {
    if (t.isNull()) return;
    if (!recordTypes.insert(t.getTypePtr()).second) {
      // Replay the classes of a memoized type as edges of this context.
      if (logEdges()) if (const auto found = typeClasses.find(t.getTypePtr()); found != typeClasses.end())
        for (const auto* r : std::vector(found->second)) logEdge(r);
      return;
    }
    if (logEdges()) {
      std::vector<const CXXRecordDecl*> collected;
      typeCollectors.push_back(&collected);
      typeRecordsOnce(t);
      typeCollectors.pop_back();
      auto& cached = typeClasses[t.getTypePtr()];
      for (const auto* r : collected) if (std::find(cached.begin(),cached.end(),r) == cached.end()) cached.push_back(r);
      return;
    }
    typeRecordsOnce(t);
  }
  void typeRecordsOnce(QualType t) {
    if (const auto* a = ast.getAsArrayType(t)) typeRecords(a->getElementType());
    if (t->isPointerType() || t->isReferenceType()) typeRecords(t->getPointeeType());
    if (const auto* m = t->getAs<MemberPointerType>()) {
      record(m->getMostRecentCXXRecordDecl()); typeRecords(m->getPointeeType());
    }
    if (const auto* f = t->getAs<FunctionProtoType>()) {
      typeRecords(f->getReturnType()); for (auto p : f->param_types()) typeRecords(p);
    }
    if (const auto* spec = t->getAs<TemplateSpecializationType>()) {
      if (const auto* td = dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl())) {
        if (!t->getAsCXXRecordDecl()) record(td->getTemplatedDecl());
      }
      const auto* td = spec->getTemplateName().getAsTemplateDecl();
      if (td && !user(td->getLocation()) && !opaqueTrait(*this,td))
        for (const auto& arg : spec->template_arguments()) argumentSystem(arg);
    }
    if (const auto* r = t->getAsCXXRecordDecl()) {
      record(r);
      // Canonical library wrapper types have no TemplateSpecializationType
      // sugar. Their element/argument classes still belong to R.
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r);
          spec && !user(spec->getSpecializedTemplate()->getLocation()) && !opaqueTrait(*this,spec))
        for (const auto& arg : spec->getTemplateArgs().asArray()) argumentSystem(arg);
    }
    if (const auto* e = t->getAs<EnumType>()) {
      associate(e->getDecl()->getDeclContext());
      if (const auto* owner = dyn_cast<CXXRecordDecl>(e->getDecl()->getDeclContext())) associatedRecord(owner);
    }
    auto canonical = ast.getCanonicalType(t);
    if (canonical != t) typeRecords(canonical);
  }
  void argumentSystem(const TemplateArgument& arg) {
    if (opaqueSystemUse) return;
    if (arg.getKind() == TemplateArgument::Type) typeRecords(arg.getAsType());
    else if (arg.getKind() == TemplateArgument::Template || arg.getKind() == TemplateArgument::TemplateExpansion) {
      const auto* td = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl();
      seed(td); systemReference(td); // S3, including an associated enclosing class.
      if (td) associate(td->getDeclContext());
    }
    else if (arg.getKind() == TemplateArgument::Declaration) systemReference(arg.getAsDecl());
    else if (arg.getKind() == TemplateArgument::Pack) for (const auto& a : arg.pack_elements()) argumentSystem(a);
  }
  void memberSeed(const FunctionDecl* f, bool unformed, const CXXRecordDecl* owner = nullptr, SeedKind kind = SeedKind::member) {
    if (!user(f->getLocation())) return;
    seed(f,true);
    if (functionTemplate(f) || unformed || (!completedBody(f) && !f->isDeleted())) bodySeed(f,f,owner,nullptr,kind); // S1/S2
    // Clang does not retain a complete per-use certificate for defaults. Keep
    // their dormant edges even when this function's body has been instantiated.
    for (unsigned i = 0; i < f->getNumParams(); ++i) {
      const auto* p = f->getParamDecl(i);
      if (p->hasDefaultArg() || p->hasUninstantiatedDefaultArg()) {
        seed(p);
        const auto* written = cast<FunctionDecl>(pattern(f));
        if (i < written->getNumParams()) seed(written->getParamDecl(i));
      }
    }
  }
  bool associatedArgument(const TemplateArgument& arg, unsigned depth) const {
    if (arg.getKind() == TemplateArgument::Type) return associatedParameter(arg.getAsType(),depth);
    if (arg.getKind() == TemplateArgument::Pack)
      for (const auto& item : arg.pack_elements()) if (associatedArgument(item,depth+1)) return true;
    if (arg.getKind() == TemplateArgument::Template || arg.getKind() == TemplateArgument::TemplateExpansion)
      if (const auto* td = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl())
        return associatedNamespaces.contains(enclosingNamespace(td->getDeclContext()));
    return depth > 64;
  }
  bool associatedParameter(QualType t, unsigned depth = 0) const {
    if (t.isNull()) return false;
    if (depth > 64 || t->isDependentType() || t->isEnumeralType()) return true;
    if (t->isPointerType() || t->isReferenceType()) return associatedParameter(t->getPointeeType(),depth+1);
    if (const auto* array = ast.getAsArrayType(t)) return associatedParameter(array->getElementType(),depth+1);
    if (const auto* member = t->getAs<MemberPointerType>()) {
      if (const auto* r = member->getMostRecentCXXRecordDecl(); r && associatedRecords.contains(r->getCanonicalDecl())) return true;
      if (associatedParameter(member->getPointeeType(),depth+1)) return true;
    }
    if (const auto* function = t->getAs<FunctionProtoType>()) {
      if (associatedParameter(function->getReturnType(),depth+1)) return true;
      for (auto p : function->param_types()) if (associatedParameter(p,depth+1)) return true;
    }
    if (const auto* r = t->getAsCXXRecordDecl()) {
      if (associatedRecords.contains(r->getCanonicalDecl())) return true;
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r))
        for (const auto& arg : spec->getTemplateArgs().asArray())
          if (associatedArgument(arg,depth+1)) return true;
    }
    return false;
  }
  void associatedRecord(const CXXRecordDecl* r) {
    if (!r) return;
    if (bounded) recordAssociations[r->getCanonicalDecl()].insert(assocSource);
    if (associatedRecords.insert(r->getCanonicalDecl()).second) associatedOrder.push_back(r->getCanonicalDecl());
    if (tracing && traceOrigin.from) traceAssociated.emplace(r->getCanonicalDecl(),traceOrigin.from);
  }
  void associatedType(QualType t) {
    if (t.isNull()) return;
    if (t->isPointerType() || t->isReferenceType()) associatedType(t->getPointeeType());
    else if (const auto* array = ast.getAsArrayType(t)) associatedType(array->getElementType());
    else if (const auto* r = t->getAsCXXRecordDecl()) associatedRecord(r);
    else if (const auto* e = t->getAs<EnumType>()) {
      associate(e->getDecl()->getDeclContext());
      if (const auto* r = dyn_cast<CXXRecordDecl>(e->getDecl()->getDeclContext())) associatedRecord(r);
    } else if (const auto* f = t->getAs<FunctionProtoType>()) {
      associatedType(f->getReturnType());
      for (auto p : f->param_types()) associatedType(p);
    } else if (const auto* m = t->getAs<MemberPointerType>()) {
      associatedRecord(m->getMostRecentCXXRecordDecl()); associatedType(m->getPointeeType());
    }
  }
  void associatedTypeArgument(const TemplateArgument& arg) {
    if (arg.getKind() == TemplateArgument::Type) associatedType(arg.getAsType());
    else if (arg.getKind() == TemplateArgument::Pack) {
      for (const auto& item : arg.pack_elements()) associatedTypeArgument(item);
    } else if (arg.getKind() == TemplateArgument::Template || arg.getKind() == TemplateArgument::TemplateExpansion)
      if (const auto* td = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl()) {
        associate(td->getDeclContext());
        if (const auto* r = dyn_cast<CXXRecordDecl>(td->getDeclContext())) associatedRecord(r);
      }
  }
  void closeRecords() {
    for (std::size_t next = 0; next < recordOrder.size(); ++next) {
      const auto* concrete = recordOrder[next];
      TraceScope origin(*this,{concrete,concrete->getLocation(),"closure over a base, member or signature",concrete});
      closureFrom = concrete; assocSource = concrete;
      associate(concrete->getDeclContext());
      associatedRecord(concrete);
      const auto* r = concrete->getDefinition();
      bool unformed = !r;
      if (!r) r = cast<CXXRecordDecl>(pattern(concrete))->getDefinition();
      if (!r) continue;
      unformed |= r->isDependentContext();
      for (const auto& base : r->bases()) {
        TraceScope origin(*this,{r,base.getBeginLoc(),"closure over a base, member or signature",concrete});
        typeRecords(base.getType());
      }
      for (const auto* d : r->decls()) {
        TraceScope origin(*this,{d,d->getLocation(),"closure over a base, member or signature",concrete});
        if (const auto* f = dyn_cast<FunctionDecl>(d)) { typeRecords(f->getType()); memberSeed(f,unformed,concrete); }
        else if (const auto* t = dyn_cast<FunctionTemplateDecl>(d)) {
          specificationSeeds(t->getTemplatedDecl());
          bodySeed(t,t->getTemplatedDecl(),concrete,nullptr,SeedKind::member);
          typeRecords(t->getTemplatedDecl()->getType());
        }
        else if (const auto* field = dyn_cast<FieldDecl>(d)) {
          typeRecords(field->getType()); if (field->hasInClassInitializer()) seed(field);
        } else if (const auto* v = dyn_cast<VarDecl>(d)) {
          typeRecords(v->getType()); if (v->isStaticDataMember()) seed(v);
        } else if (const auto* alias = dyn_cast<TypedefNameDecl>(d)) typeRecords(alias->getUnderlyingType());
        else if (const auto* indirect = dyn_cast<IndirectFieldDecl>(d)) typeRecords(indirect->getType());
      }
    }
    closureFrom = nullptr;
    // ADL-associated classes expose friends, never their other members to R.
    for (std::size_t next = 0; next < associatedOrder.size(); ++next) {
      const auto* concrete = associatedOrder[next];
      assocSource = concrete;
      const auto found = traceAssociated.find(concrete);
      TraceScope origin(*this,{concrete,concrete->getLocation(),"closure over a base, member or signature",
        found == traceAssociated.end() ? nullptr : found->second});
      associate(concrete->getDeclContext());
      if (const auto* enclosing = dyn_cast<CXXRecordDecl>(concrete->getDeclContext())) associatedRecord(enclosing);
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(concrete))
        for (const auto& arg : spec->getTemplateArgs().asArray()) associatedTypeArgument(arg);
      const auto* r = concrete->getDefinition();
      bool unformed = !r;
      if (!r) r = cast<CXXRecordDecl>(pattern(concrete))->getDefinition();
      if (!r) continue;
      unformed |= r->isDependentContext();
      for (const auto& base : r->bases()) associatedType(base.getType());
      for (const auto* fr : r->friends()) if (auto* d = fr->getFriendDecl()) {
        auto friendOrigin = traceOrigin; friendOrigin.seedRelation = "ADL-associated friend";
        TraceScope origin(*this,std::move(friendOrigin));
        if (const auto* f = dyn_cast<FunctionDecl>(d); f && adlSeed(f)) memberSeed(f,unformed,concrete,SeedKind::friendFunction);
        if (const auto* t = dyn_cast<FunctionTemplateDecl>(d); t && adlSeed(t->getTemplatedDecl())) {
          specificationSeeds(t->getTemplatedDecl());
          bodySeed(t,t->getTemplatedDecl(),concrete,nullptr,SeedKind::friendFunction);
        }
      }
    }
    assocSource = nullptr;
    // The ADL closure reads existing definitions and patterns only.
    // Do not call Sema::FindAssociatedClassesAndNamespaces: its completeness
    // checks can instantiate an unseen specialization while certifying it.
    for (const auto* f : functions) {
      if (!functionTemplate(f) || isa<CXXMethodDecl>(f) || !adlSeed(f) ||
          !associatedNamespaces.contains(enclosingNamespace(f->getDeclContext()))) continue;
      // Keep namespace templates that can accept an associated object. No
      // overload viability or dependent-parameter deduction is assumed here.
      bool candidate = false;
      for (auto* p : f->parameters()) candidate |= associatedParameter(p->getType());
      if (candidate) {
        const auto found = traceNamespaces.find(enclosingNamespace(f->getDeclContext()));
        TraceScope origin(*this,{f,f->getLocation(),"closure over a base, member or signature",
          found == traceNamespaces.end() ? nullptr : found->second,"ADL-associated namespace template"});
        specificationSeeds(f);
        bodySeed(f,f,nullptr,enclosingNamespace(f->getDeclContext()),SeedKind::namespaceTemplate);
      }
    }
  }
  // ---- A20: roots (user code handing a class to a non-user entity) ----
  // Name of the outermost entity, with inline namespaces dropped, the
  // nested namespaces kept and a leading std:: removed: "vector",
  // "ranges::__copy_fn", "__gnu_cxx::__normal_iterator", "operator==".
  static std::string entityOf(const Decl* d) {
    const NamedDecl* outer = dyn_cast_or_null<NamedDecl>(d);
    if (const auto* spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(d)) outer = spec->getSpecializedTemplate();
    std::vector<std::string> namespaces;
    for (auto* c = d ? d->getDeclContext() : nullptr; c; c = c->getParent()) {
      if (const auto* ns = dyn_cast<NamespaceDecl>(c)) {
        if (ns->isAnonymousNamespace()) return {};
        if (!ns->isInline()) namespaces.insert(namespaces.begin(),ns->getNameAsString());
      } else if (isa<TranslationUnitDecl>(c)) break;
      else if (isa<LinkageSpecDecl,ExportDecl>(c)) continue;
      else if (const auto* named = dyn_cast<NamedDecl>(c)) outer = named;
      else return {};
    }
    if (const auto* spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(outer)) outer = spec->getSpecializedTemplate();
    if (!outer) return {};
    // Names outside std keep their namespace and a leading "::", so a
    // system header's ::vector never matches the registry's std::vector.
    const bool standard = !namespaces.empty() && namespaces.front() == "std";
    std::string result = standard ? "" : "::";
    for (std::size_t i = standard ? 1 : 0; i < namespaces.size(); ++i) result += namespaces[i] + "::";
    return result + outer->getNameAsString();
  }
  const LibraryOperation* operationRow(std::string_view entity) const {
    const auto& registry = embeddedLibraryOperations();
    if (const auto* row = registry.find(model.dialect,entity)) return row;
    // Verified category/identity/base/transform/opaque traits (portable-traits)
    // inspect only the type, never a member (§4.7 opaque traits).
    static const LibraryOperation opaque{"","opaque trait","test","","verified",{},{},{}};
    if (entity == "opaque trait" || opaqueTraitNames.contains(entity)) return &opaque;
    // X_v<T> is X<T>::value and X_t<T> is X<T>::type ([meta.type.synop]).
    if (entity.ends_with("_v") || entity.ends_with("_t"))
      if (const auto* row = registry.find(model.dialect,entity.substr(0,entity.size()-2)); row && row->kind == "test") return row;
    return nullptr;
  }
  // parameter: a container's non-element type argument (an allocator): a
  // registered standard type or a pointer, never a user class.
  enum class Role { element, range, iterator, parameter, unknown };
  static std::string_view roleName(Role r) {
    return r == Role::element ? "element" : r == Role::range ? "range" : r == Role::iterator ? "iterator" :
        r == Role::parameter ? "container parameter" : "unregistered position";
  }
  struct Walk {
    std::vector<std::pair<const CXXRecordDecl*,Role>> classes;
    bool dependent = false, memberPointer = false, templateTemplate = false;
    std::string unregistered; // first unregistered wrapper on a path to a class
    std::string unsafe;       // role of a dependent type in a non-element position
  };
  // Every user class reachable from a type handed to a non-user entity, with
  // its role: element types of registered containers and iterator wrappers,
  // pointees and array elements are elements; anything else is unknown.
  void walkType(QualType t, Role role, Walk& out, unsigned depth = 0) {
    if (t.isNull() || depth > 64) { out.dependent |= depth > 64; return; }
    t = ast.getCanonicalType(t.getNonReferenceType()).getUnqualifiedType();
    if (t->isDependentType()) {
      out.dependent = true;
      // A dependent type in a non-element position may become a user class
      // there (Codex review round 3).
      if (role != Role::element && t->getAs<TemplateTypeParmType>() && out.unsafe.empty()) out.unsafe = std::string(roleName(role));
    }
    if (const auto* p = t->getAs<PointerType>()) { walkType(p->getPointeeType(),role == Role::unknown ? role : Role::element,out,depth+1); return; }
    if (const auto* array = ast.getAsArrayType(t)) { walkType(array->getElementType(),role == Role::unknown ? role : Role::element,out,depth+1); return; }
    if (const auto* m = t->getAs<MemberPointerType>()) {
      out.memberPointer = true;
      if (const auto* r = m->getMostRecentCXXRecordDecl()) walkType(ast.getCanonicalTagType(r),Role::unknown,out,depth+1);
      walkType(m->getPointeeType(),Role::unknown,out,depth+1);
      return;
    }
    if (const auto* f = t->getAs<FunctionProtoType>()) {
      walkType(f->getReturnType(),Role::unknown,out,depth+1);
      for (auto p : f->param_types()) walkType(p,Role::unknown,out,depth+1);
      return;
    }
    if (const auto* spec = t->getAs<TemplateSpecializationType>()) {
      // Dependent specialization: a registered non-user template keeps its
      // roles; anything else is an unknown position.
      const auto* td = spec->getTemplateName().getAsTemplateDecl();
      const auto* row = td && !user(td->getLocation()) ? operationRow(entityOf(td)) : nullptr;
      const bool wrapper = row && (row->kind == "container" || row->kind == "iterator" || row->kind == "test");
      const auto inner = !wrapper || role == Role::unknown ? Role::unknown : row->kind == "iterator" ? Role::iterator : Role::element;
      const auto args = spec->template_arguments();
      for (std::size_t i = 0; i < args.size(); ++i)
        walkArgument(args[i],i && row && row->kind == "container" && inner == Role::element ? Role::parameter : inner,out,depth+1);
      return;
    }
    const auto* r = t->getAsCXXRecordDecl();
    if (!r) return;
    if (user(r->getLocation())) { out.classes.emplace_back(r->getCanonicalDecl(),role); return; }
    // A non-user class: walk the arguments of every enclosing specialization.
    for (const DeclContext* c = r; c; c = c->getParent()) {
      const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(c);
      if (!spec) continue;
      const auto* row = operationRow(entityOf(spec));
      // Test traits nest (disjunction<is_same<C,X>>): C is only tested.
      // Nested classes of a registered entity belong to it (span::__iter_tag).
      const bool wrapper = row && (row->kind == "container" || row->kind == "iterator" || row->kind == "test");
      const auto before = out.classes.size();
      // An iterator wrapper's argument is an iterator (a user class there is
      // unregistered); an unregistered outer position stays unknown inside
      // registered wrappers (Codex review round 1).
      const auto inner = !wrapper || role == Role::unknown ? Role::unknown : row->kind == "iterator" ? Role::iterator : Role::element;
      const auto args = spec->getTemplateArgs().asArray();
      for (std::size_t i = 0; i < args.size(); ++i) walkArgument(args[i],i && row && row->kind == "container" && inner == Role::element ? Role::parameter : inner,out,depth+1);
      if (!wrapper && out.classes.size() > before && out.unregistered.empty()) out.unregistered = entityOf(spec) + (c == r ? "" : " member " + r->getQualifiedNameAsString());
    }
  }
  void walkArgument(const TemplateArgument& arg, Role role, Walk& out, unsigned depth) {
    switch (arg.getKind()) {
    case TemplateArgument::Type: walkType(arg.getAsType(),role,out,depth); break;
    case TemplateArgument::Pack: for (const auto& item : arg.pack_elements()) walkArgument(item,role,out,depth); break;
    case TemplateArgument::Template: case TemplateArgument::TemplateExpansion: out.templateTemplate = true; break;
    case TemplateArgument::Declaration:
      if (const auto* d = arg.getAsDecl(); d && user(d->getLocation())) {
        out.memberPointer |= isa<CXXMethodDecl,FieldDecl>(d);
        if (const auto* owner = dyn_cast<CXXRecordDecl>(d->getDeclContext())) out.classes.emplace_back(owner->getCanonicalDecl(),Role::unknown);
      }
      break;
    case TemplateArgument::Expression: out.dependent |= arg.getAsExpr()->isInstantiationDependent(); break;
    default: break;
    }
  }
  // One hand-off: dependent ones become global roots when their context is
  // reachable from system code or is a constraint (§4.7 A20 global roots).
  void addRoot(const Walk& w, const LibraryOperation* row, const Decl* referenced, const std::string& entity, std::string failure,
               bool constraint, const std::vector<Node>& contexts) {
    if (!bounded) return;
    if (w.memberPointer && failure.empty()) failure = entity + ": member pointer";
    if (w.templateTemplate && failure.empty()) failure = entity + ": template template argument";
    if (!row && failure.empty()) failure = "unregistered " + (entity.empty() ? std::string("entity") : entity);
    if (!w.unsafe.empty() && failure.empty()) failure = entity + ": dependent " + w.unsafe;
    if (w.dependent && (constraint || !contexts.empty()))
      dependentRoots.push_back({{referenced,row,entity,failure},contexts,constraint});
    for (const auto& [r,role] : w.classes) {
      Root root{referenced,row,entity,failure};
      if (root.failure.empty() && role != Role::element)
        root.failure = entity + ": " + std::string(roleName(role)) + (w.unregistered.empty() ? "" : " in " + w.unregistered);
      roots[r].push_back(std::move(root));
    }
  }
};
// The outermost name below std (allowing ABI inline namespaces) identifies a
// standard trait. A nested name or a same-named user template is not a trait.
const NamedDecl* standardOwner(const Decl* d) {
  const NamedDecl* outer = dyn_cast_or_null<NamedDecl>(d);
  for (auto* c = d ? d->getDeclContext() : nullptr; c; c = c->getParent()) {
    if (const auto* ns = dyn_cast<NamespaceDecl>(c)) {
      if (ns->getName() == "std" && ns->getParent()->getRedeclContext()->isTranslationUnit()) return outer;
      if (!ns->isInline()) return nullptr;
    } else if (const auto* named = dyn_cast<NamedDecl>(c)) outer = named;
    else return nullptr;
  }
  return nullptr;
}
bool opaqueTrait(const Analysis& a, const Decl* d) {
  if (!d) return false;
  if (const auto found = a.opaqueTraits.find(d); found != a.opaqueTraits.end()) return found->second;
  const auto* name = standardOwner(d);
  const bool opaque = name && !a.user(name->getLocation()) && a.opaqueTraitNames.contains(name->getNameAsString());
  a.opaqueTraits.emplace(d,opaque);
  return opaque;
}
// Instantiations live under their namespace, not under the expression that
// requested them. Build their use graph before collecting R, so a helper used
// only by opaque traits is excluded too. Keep concrete specializations separate
// and consider every use: a shared helper can also evaluate a non-opaque trait.
class SystemEvaluations final : public RecursiveASTVisitor<SystemEvaluations> {
  Analysis& a;
  // Alias templates have no specialization declarations. Keep their substituted
  // Types as distinct nodes rather than merging every use of the alias primary.
  using Key = std::pair<const Decl*,const Type*>;
  Key current{};
  std::map<Key,std::set<Key>> edges;
  std::set<Key> opaque, exposed;
  std::set<const Type*> aliases;
  struct Written { unsigned end; Key owner; };
  std::map<FileID,std::map<unsigned,Written>> written;
  std::vector<std::pair<clang::SourceLocation,Key>> instantiations;
  const Decl* owner(const Decl* d) const {
    const Decl* result = nullptr;
    for (; d; d = dyn_cast_or_null<Decl>(d->getDeclContext())) {
      if (isa<NamespaceDecl,TranslationUnitDecl>(d)) break;
      if (isa<NamedDecl>(d)) result = d;
    }
    if (!result || a.user(result->getLocation())) return nullptr;
    if (const auto* f = dyn_cast<FunctionDecl>(result); f && f->getDescribedFunctionTemplate()) result = f->getDescribedFunctionTemplate();
    if (const auto* r = dyn_cast<CXXRecordDecl>(result); r && r->getDescribedClassTemplate()) result = r->getDescribedClassTemplate();
    if (const auto* v = dyn_cast<VarDecl>(result); v && v->getDescribedVarTemplate()) result = v->getDescribedVarTemplate();
    if (const auto* t = dyn_cast<TypeAliasDecl>(result); t && t->getDescribedAliasTemplate()) result = t->getDescribedAliasTemplate();
    return result->getCanonicalDecl();
  }
  void use(Key target) {
    if (!target.first) return;
    if (opaqueTrait(a,target.first)) opaque.insert(target);
    if (current.first) edges[current].insert(target);
    else if (!opaqueTrait(a,target.first)) exposed.insert(target);
  }
  void use(const Decl* d) { use({owner(d),nullptr}); }
  void type(QualType t) {
    if (t.isNull()) return;
    if (const auto* spec = dyn_cast<TemplateSpecializationType>(t.getTypePtr())) {
      if (spec->isTypeAlias()) {
        const Key alias{owner(spec->getTemplateName().getAsTemplateDecl()),spec};
        use(alias);
        // Traverse the substituted sugar, including qualified member aliases;
        // desugaring straight to a record loses the helper specialization.
        if (alias.first && aliases.insert(spec).second) {
          const auto saved = current;
          current = alias;
          TraverseType(spec->getAliasedType());
          current = saved;
        }
      } else {
        use(spec->getTemplateName().getAsTemplateDecl());
        if (const auto* r = spec->getAsCXXRecordDecl()) use(r);
      }
    } else if (const auto* r = t->getAsCXXRecordDecl()) use(r);
  }
  void close(std::set<Key>& nodes, bool stopAtOpaque = false) const {
    std::vector<Key> pending(nodes.begin(),nodes.end());
    for (std::size_t i = 0; i < pending.size(); ++i) {
      if (stopAtOpaque && opaqueTrait(a,pending[i].first)) continue;
      const auto found = edges.find(pending[i]);
      if (found != edges.end()) for (auto d : found->second)
        if (nodes.insert(d).second) pending.push_back(d);
    }
  }
public:
  explicit SystemEvaluations(Analysis& analysis) : a(analysis) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  // VisitTypeLoc already records these types and alias substitutions. Walking
  // their underlying Types again adds duplicate edges on large library ASTs.
  bool shouldWalkTypesOfTypeLocs() const { return false; }
  bool TraverseDecl(Decl* d) {
    if (!d) return true;
    const auto saved = current;
    current = {owner(d),nullptr};
    if (current.first && opaqueTrait(a,current.first)) opaque.insert(current);
    clang::SourceLocation poi;
    if (const auto* c = dyn_cast<ClassTemplateSpecializationDecl>(d)) poi = c->getPointOfInstantiation();
    if (const auto* v = dyn_cast<VarTemplateSpecializationDecl>(d)) poi = v->getPointOfInstantiation();
    if (const auto* f = dyn_cast<FunctionDecl>(d)) poi = f->getPointOfInstantiation();
    if (current.first && poi.isValid()) instantiations.emplace_back(poi,current);
    if (current.first && isa<ConceptDecl>(d)) {
      const auto begin = a.sm.getDecomposedLoc(a.sm.getExpansionLoc(d->getBeginLoc()));
      const auto end = a.sm.getDecomposedLoc(a.sm.getExpansionLoc(d->getEndLoc()));
      if (begin.first.isValid() && begin.first == end.first)
        written[begin.first].insert_or_assign(begin.second,Written{end.second,current});
    }
    const bool ok = RecursiveASTVisitor::TraverseDecl(d);
    current = saved;
    return ok;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) { use(e->getDecl()); return true; }
  bool VisitMemberExpr(MemberExpr* e) { use(e->getMemberDecl()); return true; }
  bool VisitCallExpr(CallExpr* e) { use(e->getDirectCallee()); return true; }
  bool VisitTypeLoc(TypeLoc l) { type(l.getType()); return true; }
  bool VisitTemplateSpecializationType(TemplateSpecializationType* t) { type(QualType(t,0)); return true; }
  bool TraverseConceptReference(ConceptReference* r) {
    use(r->getNamedConcept());
    return RecursiveASTVisitor::TraverseConceptReference(r);
  }
  void finish() {
    // Successful concept satisfaction need not retain its evaluated expression.
    // Only concepts need POI edges: using a class/function/alias primary's source
    // range would mix helpers belonging to distinct concrete specializations.
    for (const auto& [location,target] : instantiations) {
      const auto point = a.sm.getDecomposedLoc(a.sm.getExpansionLoc(location));
      const auto file = written.find(point.first);
      if (file == written.end()) continue;
      auto it = file->second.upper_bound(point.second);
      while (it != file->second.begin()) {
        --it;
        if (point.second <= it->second.end) { edges[it->second.owner].insert(target); break; }
      }
    }
    close(opaque); close(exposed,true);
  }
  // A20 attribution: the system use graph from one owner (§4.7).
  const Decl* ownerOf(const Decl* d) const { return d ? owner(d) : nullptr; }
  const std::set<const Decl*>& reachable(const Decl* from) const {
    auto [found,inserted] = reach.try_emplace(from);
    if (!inserted || !from) return found->second;
    std::set<Key> seen;
    std::vector<Key> pending;
    for (auto it = edges.lower_bound({from,nullptr}); it != edges.end() && it->first.first == from; ++it)
      if (seen.insert(it->first).second) pending.push_back(it->first);
    for (std::size_t i = 0; i < pending.size(); ++i) {
      found->second.insert(pending[i].first);
      if (const auto next = edges.find(pending[i]); next != edges.end())
        for (const auto& target : next->second) if (seen.insert(target).second) pending.push_back(target);
    }
    found->second.insert(from);
    return found->second;
  }
  mutable std::map<const Decl*,std::set<const Decl*>> reach;
  bool onlyOpaque(const Decl* d) const {
    const Key key{owner(d),nullptr};
    return key.first && (opaqueTrait(a,key.first) || (opaque.contains(key) && !exposed.contains(key)));
  }
};
// Walk the entire TU, including instantiated system bodies. POIs alone miss a
// specialization first instantiated by user code and subsequently used by a library.
class ConstexprArms final : public RecursiveASTVisitor<ConstexprArms> {
  Analysis& a;
  const SystemEvaluations& evaluations;
  std::vector<const Decl*> contexts;
  std::set<const IfStmt*> seen;
  std::set<const Expr*> callCallees;
  std::map<DeclarationName,std::vector<const NamedDecl*>> names;
  struct DependentReference {
    DeclarationName name;
    std::vector<const Decl*> contexts;
    std::set<const FunctionDecl*> bodies;
    Analysis::TraceOrigin origin;
    // Set for C<args>::name with C a namespace-scope user class template.
    const ClassTemplateDecl* qualifier = nullptr;
  };
  std::vector<DependentReference> dependentReferences;
  void dependent(DeclarationName name, clang::SourceLocation location, const ClassTemplateDecl* qualifier = nullptr) {
    // System patterns cannot reach arbitrary user declarations by spelling.
    // Their concrete instantiations are traversed, and R/S1-S4 bound new uses.
    if (!systemContext(location))
      dependentReferences.push_back({name,contexts,a.activeBodies,a.traceOrigin,qualifier});
  }
  // Qualified lookup of C<args>::name finds only members of the selected
  // specialization of C (primary, partial or explicit) or of its bases; never
  // friends or unrelated declarations with the same spelling. Without bases or
  // using-declarations in any of those classes, the candidates are exactly the
  // declarations semantically nested in one of them. Otherwise, or for any
  // other qualifier, rule 5's name-wide fallback applies (nullptr here).
  static const ClassTemplateDecl* qualifierTemplate(NestedNameSpecifier qualifier) {
    if (!qualifier || !qualifier.getAsType()) return nullptr;
    const auto* spec = qualifier.getAsType()->getAs<TemplateSpecializationType>();
    const auto* td = spec ? dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl()) : nullptr;
    if (!td || !td->getDeclContext()->getRedeclContext()->isFileContext() || td->getInstantiatedFromMemberTemplate()) return nullptr;
    return td->getCanonicalDecl();
  }
  static bool closedMembers(const CXXRecordDecl* r) {
    if (!r || !r->hasDefinition()) return true;
    r = r->getDefinition();
    if (r->getNumBases() || r->getNumVBases()) return false;
    for (const auto* d : r->decls())
      if (isa<BaseUsingDecl,UsingShadowDecl,UnresolvedUsingValueDecl,UnresolvedUsingTypenameDecl,UsingPackDecl>(d)) return false;
    return true;
  }
  static bool closedMembers(const ClassTemplateDecl* td) {
    if (!closedMembers(td->getTemplatedDecl())) return false;
    for (const auto* spec : td->specializations()) if (!closedMembers(spec)) return false;
    SmallVector<ClassTemplatePartialSpecializationDecl*,4> partial;
    const_cast<ClassTemplateDecl*>(td)->getPartialSpecializations(partial);
    for (const auto* spec : partial) if (!closedMembers(spec)) return false;
    return true;
  }
  static bool memberOf(const NamedDecl* d, const ClassTemplateDecl* td) {
    for (const auto* context = d->getDeclContext(); context; context = context->getParent()) {
      if (context->isFileContext() || context->isFunctionOrMethod()) return false;
      const auto* r = dyn_cast<CXXRecordDecl>(context);
      if (!r) continue;
      if (const auto* described = r->getDescribedClassTemplate(); described && described->getCanonicalDecl() == td) return true;
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r); spec && spec->getSpecializedTemplate()->getCanonicalDecl() == td) return true;
    }
    return false;
  }
  bool systemContext(clang::SourceLocation l) const {
    if (l.isValid() && (!a.user(l) || a.sm.isInSystemHeader(l))) return true;
    for (auto* d : contexts) if (d->getLocation().isValid() && (!a.user(d->getLocation()) || a.sm.isInSystemHeader(d->getLocation()))) return true;
    return false;
  }
  // ---- A20 roots (§4.7 System use): user code hands classes to a non-user
  // entity. Concrete hand-offs are roots of the classes reached; dependent
  // ones are kept with their context and become global roots when that
  // context is a constraint or is reachable from system code.
  std::set<const Expr*> rootCallees;
  bool rootSite(clang::SourceLocation l) const { return a.bounded && !systemContext(l); }
  bool constraintContext(clang::SourceLocation l) const {
    if (requiresDepth) return true;
    for (const auto* d : contexts) {
      if (isa<ConceptDecl,TypeAliasTemplateDecl>(d)) return true;
      if (const auto* alias = dyn_cast<TypeAliasDecl>(d); alias && alias->getDescribedAliasTemplate()) return true;
    }
    return templateHead(l);
  }
  std::vector<Node> rootContexts() const {
    std::vector<Node> result;
    for (const auto* source : contexts) if (a.user(source->getLocation()) && isa<NamedDecl>(source) && !isa<NamespaceDecl>(source)) {
      const auto* f = dyn_cast<FunctionDecl>(source);
      result.push_back({pattern(source),f && !a.activeBodies.contains(f)});
    }
    return result;
  }
  void root(const Analysis::Walk& w, const LibraryOperation* row, const Decl* referenced, const std::string& entity, clang::SourceLocation l, std::string failure = {}) {
    if (w.classes.empty() && !w.dependent) return;
    a.addRoot(w,row,referenced,entity,std::move(failure),constraintContext(l),w.dependent ? rootContexts() : std::vector<Node>{});
  }
  // A non-user template named with arguments (type, concept or variable).
  void templateRoot(const TemplateDecl* td, const Decl* referenced, llvm::ArrayRef<TemplateArgument> args, clang::SourceLocation l) {
    if (!td || a.user(td->getLocation())) return;
    const auto entity = Analysis::entityOf(td);
    const auto* row = opaqueTrait(a,td) ? a.operationRow("opaque trait") : a.operationRow(entity);
    const bool typed = row && row->kind != "algorithm";
    Analysis::Walk w;
    // An iterator wrapper's arguments are iterators (see walkType).
    const auto role = !typed ? Analysis::Role::unknown : row->kind == "iterator" ? Analysis::Role::iterator : Analysis::Role::element;
    for (std::size_t i = 0; i < args.size(); ++i)
      a.walkArgument(args[i],i && row && row->kind == "container" ? Analysis::Role::parameter : role,w,0);
    root(w,typed ? row : nullptr,referenced ? referenced : td,entity,l,row && !typed ? entity + ": not a type" : std::string{});
  }
  // The canonical form of a user alias that names a non-user specialization.
  void aliasRoot(QualType t, clang::SourceLocation l) {
    if (t.isNull() || t->isDependentType()) return;
    const auto* spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(ast().getCanonicalType(t.getNonReferenceType())->getAsCXXRecordDecl());
    if (spec && !a.user(spec->getLocation())) templateRoot(spec->getSpecializedTemplate(),spec,spec->getTemplateArgs().asArray(),l);
  }
  ASTContext& ast() const { return a.ast; }
  // A call of a non-user function: the registry assigns each argument a role.
  void callRoot(const FunctionDecl* f, const Expr* callee, llvm::ArrayRef<const Expr*> args, const Expr* object, const NamedDecl* cpo, clang::SourceLocation l) {
    Analysis::Walk w;
    const auto* method = dyn_cast<CXXMethodDecl>(f);
    std::string entity, failure;
    const LibraryOperation* row = nullptr;
    if (cpo) entity = Analysis::entityOf(cpo);
    else if (method && !method->isStatic()) entity = Analysis::entityOf(method->getParent());
    else if (f->isOverloadedOperator()) {
      // Operators of an iterator wrapper apply nothing to its value type.
      for (const auto* p : f->parameters()) if (const auto* r = p->getType().getNonReferenceType()->getAsCXXRecordDecl()) {
        if (const auto* x = a.operationRow(Analysis::entityOf(r)); x && x->kind == "iterator") { entity = x->entity; row = x; }
        break;
      }
      if (!row) entity = Analysis::entityOf(f);
    } else entity = Analysis::entityOf(f);
    if (!row) row = a.operationRow(entity);
    auto explicitArguments = [&](Analysis::Role role) {
      if (const auto* r = dyn_cast_or_null<DeclRefExpr>(callee ? callee->IgnoreParenImpCasts() : nullptr); r && r->hasExplicitTemplateArgs())
        for (const auto& arg : r->template_arguments()) a.walkArgument(arg.getArgument(),role,w,0);
    };
    if (row && (row->kind == "container" || row->kind == "iterator")) {
      if (object) a.walkType(object->getType(),Analysis::Role::element,w);
      else if (method) a.walkType(a.ast.getCanonicalTagType(method->getParent()),Analysis::Role::element,w);
      // Member templates take iterators or ranges unless they forward
      // constructor arguments; other parameters have the class's element types.
      // An iterator wrapper's operations take iterators (and integers).
      const auto role = row->kind == "iterator" ? Analysis::Role::iterator : !f->getPrimaryTemplate() || row->forwarding.contains(f->getNameAsString()) ||
          (isa<CXXConstructorDecl>(f) && row->forwarding.contains(method->getParent()->getNameAsString())) ? Analysis::Role::element : Analysis::Role::iterator;
      for (const auto* arg : args) a.walkType(arg->getType(),role,w);
      explicitArguments(Analysis::Role::unknown);
    } else if (row && row->kind == "algorithm" && !method == !cpo) {
      if (!row->role(args.size(),0) && !args.empty()) failure = entity + ": arity " + std::to_string(args.size());
      if (row->roles.find(args.size()) == row->roles.end() && !row->roles.contains(LibraryOperation::variadicArity))
        failure = entity + ": arity " + std::to_string(args.size());
      for (std::size_t i = 0; i < args.size(); ++i) {
        const auto* r = row->role(args.size(),i);
        // A callable is invoked: () and conversion functions (K) apply.
        const auto role = !r ? Analysis::Role::unknown : *r == OperationRole::element || *r == OperationRole::callable ? Analysis::Role::element :
            *r == OperationRole::range ? Analysis::Role::range : Analysis::Role::iterator;
        a.walkType(args[i]->getType(),role,w);
      }
      explicitArguments(Analysis::Role::element);
    } else {
      if (row && failure.empty()) failure = entity + ": not callable";
      if (object) a.walkType(object->getType(),Analysis::Role::unknown,w);
      if (method) a.walkType(a.ast.getCanonicalTagType(method->getParent()),Analysis::Role::unknown,w);
      for (const auto* arg : args) a.walkType(arg->getType(),Analysis::Role::unknown,w);
      if (const auto* targs = f->getTemplateSpecializationArgs()) for (const auto& arg : targs->asArray()) a.walkArgument(arg,Analysis::Role::unknown,w,0);
    }
    root(w,row,cpo ? static_cast<const Decl*>(cpo) : f,entity,l,failure);
  }
  Analysis::TraceScope trace(std::string kind, clang::SourceLocation location, const Decl* declaration = nullptr) {
    if (!a.tracing) return Analysis::TraceScope(a,{});
    auto origin = a.traceOrigin;
    if (origin.kind != "concept satisfaction check" && origin.kind != "type trait instantiation") origin.kind = std::move(kind);
    origin.location = location;
    if (declaration) {
      origin.declaration = declaration;
      // A system template can be written in user code; its own declaration
      // supplies the system location in that case.
      if (a.user(location) && !a.sm.isInSystemHeader(location)) origin.location = declaration->getLocation();
    }
    if (const auto* source = origin.declaration) {
      const auto name = a.traceName(source);
      const auto file = a.sm.getFilename(source->getLocation());
      if (isa<ConceptDecl>(source)) origin.kind = "concept satisfaction check";
      else if (file.contains("type_traits") || name.starts_with("std::is_") || name.starts_with("std::__is_")) origin.kind = "type trait instantiation";
    }
    return Analysis::TraceScope(a,std::move(origin));
  }
  void site(const FunctionDecl* f, const Expr* callee, const CallExpr* call = nullptr) {
    if (!f || !a.user(f->getLocation())) return;
    Site s; s.contexts = contexts;
    if (callee) {
      callee = callee->IgnoreParenImpCasts();
      if (auto* r = dyn_cast<DeclRefExpr>(callee); r && r->hasExplicitTemplateArgs())
        s.arguments.assign(r->template_arguments().begin(),r->template_arguments().end());
      if (auto* r = dyn_cast<MemberExpr>(callee); r && r->hasExplicitTemplateArgs())
        s.arguments.assign(r->template_arguments().begin(),r->template_arguments().end());
    }
    // Only a parameter occurring in a deducible position owns this source.
    // In particular f(int) supplies no evidence for f's template defaults.
    if (call) if (const auto* primary = f->getPrimaryTemplate()) {
      const auto* params = primary->getTemplateParameters();
      auto collect = [&](auto&& self, QualType t, const Expr* arg, unsigned depth) -> void {
        if (t.isNull() || depth > 32) { s.deductionUnavailable = true; return; }
        const auto* raw = t.getTypePtr();
        if (const auto* p = dyn_cast<TemplateTypeParmType>(raw)) {
          for (unsigned i = 0; i < params->size(); ++i)
            if (params->getParam(i) == p->getDecl()) s.deduced[i].push_back(arg);
        } else if (const auto* r = dyn_cast<ReferenceType>(raw)) self(self,r->getPointeeType(),arg,depth+1);
        else if (const auto* p = dyn_cast<PointerType>(raw)) self(self,p->getPointeeType(),arg,depth+1);
        else if (const auto* spec = dyn_cast<TemplateSpecializationType>(raw)) {
          // Alias templates and qualified dependent names can be non-deduced.
          if (!isa_and_nonnull<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl())) {
            s.deductionUnavailable |= t->isDependentType(); return;
          }
          for (const auto& x : spec->template_arguments()) {
            if (x.getKind() == TemplateArgument::Type) self(self,x.getAsType(),arg,depth+1);
            if (x.getKind() == TemplateArgument::Expression)
              if (const auto* ref = dyn_cast<DeclRefExpr>(x.getAsExpr()->IgnoreParenImpCasts()))
                for (unsigned i = 0; i < params->size(); ++i)
                  if (params->getParam(i) == ref->getDecl()) s.deduced[i].push_back(arg);
          }
        } else s.deductionUnavailable |= t->isDependentType();
      };
      const auto* written = primary->getTemplatedDecl();
      for (unsigned i = 0; i < std::min(written->getNumParams(),call->getNumArgs()); ++i)
        collect(collect,written->getParamDecl(i)->getType(),call->getArg(i),0);
    }
    a.sites[f->getCanonicalDecl()].push_back(std::move(s));
  }
public:
  ConstexprArms(Analysis& x, const SystemEvaluations& uses) : a(x), evaluations(uses) {}
  void resolveDependentReferences() {
    // Rule 5's name-wide fallback applies to dormant user template references.
    // Resolve after the whole TU, so later declarations and ADL candidates count.
    for (const auto& r : dependentReferences) {
      const auto found = names.find(r.name);
      a.activeBodies = r.bodies;
      Analysis::TraceScope origin(a,r.origin);
      if (found == names.end()) continue;
      const bool narrowed = r.qualifier && closedMembers(r.qualifier);
      for (const auto* d : found->second) if (!narrowed || memberOf(d,r.qualifier)) a.reference(d,r.contexts,false);
    }
    a.activeBodies.clear();
  }
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool TraverseDecl(Decl* d) {
    if (!d) return true;
    const bool savedOpaque = a.opaqueSystemUse;
    a.opaqueSystemUse = evaluations.onlyOpaque(d);
    // Default arguments, default member initializers, template parameters and
    // alias templates: no closure there is a stable deduction source.
    std::optional<Excluded> lambdaContext;
    if (isa<ParmVarDecl,FieldDecl,TemplateTypeParmDecl,NonTypeTemplateParmDecl,TemplateTemplateParmDecl,TypeAliasDecl,TypeAliasTemplateDecl,ConceptDecl>(d))
      lambdaContext.emplace(excluded);
    contexts.push_back(d);
    auto source = a.traceOrigin;
    if (isa<NamedDecl>(d) && !cast<NamedDecl>(d)->getDeclName().isEmpty() && !isa<ParmVarDecl>(d) && d->getLocation().isValid() && (!a.user(d->getLocation()) || a.sm.isInSystemHeader(d->getLocation()))) {
      source.declaration = d; source.location = d->getLocation();
    }
    Analysis::TraceScope origin(a,std::move(source));
    // The innermost system declaration owns the R edges recorded inside it.
    const auto* savedOwner = a.edgeOwner;
    if (isa<NamedDecl>(d) && d->getLocation().isValid()) {
      if (!a.user(d->getLocation()) || a.sm.isInSystemHeader(d->getLocation())) { if (!cast<NamedDecl>(d)->getDeclName().isEmpty()) a.edgeOwner = d; }
      else a.edgeOwner = nullptr;
    }
    if (const auto* f = dyn_cast<FunctionDecl>(d)) {
      const auto* key = pattern(f);
      a.edge({key},{key,true});
      a.functionStatementDepth[f] = a.statementDepth;
      for (const auto* p : f->parameters())
        if (p->hasDefaultArg() || p->hasUninstantiatedDefaultArg()) a.edge({key,true},{pattern(p)});
      if (const auto* m = dyn_cast<CXXMethodDecl>(f)) {
        const auto* r = m->getParent()->getDefinition();
        if (!r) r = cast<CXXRecordDecl>(pattern(m->getParent()))->getDefinition();
        if (r) for (const auto* member : r->decls())
          if ((isa<FieldDecl>(member) && cast<FieldDecl>(member)->hasInClassInitializer()) ||
              (isa<VarDecl>(member) && cast<VarDecl>(member)->isStaticDataMember() &&
               (cast<VarDecl>(member)->hasInit() || cast<VarDecl>(pattern(member))->hasInit())))
            a.edge({key,true},{pattern(member)});
      }
    }
    const bool ok = RecursiveASTVisitor::TraverseDecl(d);
    contexts.pop_back(); a.opaqueSystemUse = savedOpaque; a.edgeOwner = savedOwner; return ok;
  }
  const CXXRecordDecl* fixedQualifier(Stmt* s) const {
    const FunctionDecl* f = nullptr;
    const auto* e = dyn_cast<Expr>(s);
    if (!e || e->isInstantiationDependent()) return nullptr;
    if (const auto* ref = dyn_cast<DeclRefExpr>(e)) f = dyn_cast<FunctionDecl>(ref->getDecl());
    if (const auto* member = dyn_cast<MemberExpr>(e)) f = dyn_cast<FunctionDecl>(member->getMemberDecl());
    const auto* method = dyn_cast_or_null<CXXMethodDecl>(f);
    return method && a.completedBody(method) ? method->getParent()->getCanonicalDecl() : nullptr;
  }
  bool dataTraverseStmtPre(Stmt* s) {
    ++a.statementDepth;
    if (const auto* r = fixedQualifier(s)) a.fixedQualifiers.insert(r);
    for (const auto* d : contexts)
      if (const auto* f = dyn_cast<FunctionDecl>(d); f && f->doesThisDeclarationHaveABody() && f->getBody() == s)
        a.activeBodies.insert(f);
    return true;
  }
  bool dataTraverseStmtPost(Stmt* s) {
    if (const auto* r = fixedQualifier(s)) a.fixedQualifiers.erase(a.fixedQualifiers.find(r));
    for (const auto* d : contexts)
      if (const auto* f = dyn_cast<FunctionDecl>(d); f && f->doesThisDeclarationHaveABody() && f->getBody() == s)
        a.activeBodies.erase(f);
    --a.statementDepth;
    return true;
  }
  bool TraverseConceptReference(ConceptReference* reference) {
    auto origin = trace("concept satisfaction check",reference->getBeginLoc(),reference->getNamedConcept());
    const bool savedOpaque = a.opaqueSystemUse;
    a.opaqueSystemUse |= opaqueTrait(a,reference->getNamedConcept());
    const bool savedRoot = a.rootEdge;
    a.rootEdge = !systemContext(reference->getBeginLoc());
    if (!a.user(reference->getNamedConcept()->getLocation()))
      if (const auto* args = reference->getTemplateArgsAsWritten()) {
        for (const auto& arg : args->arguments()) a.argumentSystem(arg.getArgument());
        if (rootSite(reference->getBeginLoc())) {
          std::vector<TemplateArgument> written;
          for (const auto& arg : args->arguments()) written.push_back(arg.getArgument());
          templateRoot(reference->getNamedConcept(),nullptr,written,reference->getBeginLoc());
        }
      }
    a.rootEdge = savedRoot;
    const bool ok = RecursiveASTVisitor::TraverseConceptReference(reference);
    a.opaqueSystemUse = savedOpaque;
    return ok;
  }
  bool TraverseTypeTraitExpr(TypeTraitExpr* expression, DataRecursionQueue* queue = nullptr) {
    auto origin = trace("type trait instantiation",expression->getExprLoc());
    return RecursiveASTVisitor::TraverseTypeTraitExpr(expression,queue);
  }
  bool TraverseTemplateArgumentLoc(const TemplateArgumentLoc& l) {
    auto origin = trace("template argument of a system template",l.getLocation());
    const auto& arg = l.getArgument();
    if (arg.getKind() == TemplateArgument::Template || arg.getKind() == TemplateArgument::TemplateExpansion) {
      const auto* d = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl();
      // A20: a non-user template passed as a template template argument can
      // be applied to any class (Codex finding 2): no class is narrowed.
      if (rootSite(l.getLocation()) && d && !a.user(d->getLocation()) && a.globalFull.empty())
        a.globalFull = "template template argument " + Analysis::entityOf(d);
      a.reference(d,contexts,systemContext(l.getLocation()));
      if (a.constrainedAnalysis && isa_and_nonnull<ClassTemplateDecl>(d)) for (const auto* source : contexts) {
        const auto* f = dyn_cast<FunctionDecl>(source);
        if (a.user(source->getLocation()) && isa<NamedDecl>(source))
          a.classUses.push_back({constructorPattern(cast<ClassTemplateDecl>(d)->getTemplatedDecl()),{pattern(source),f && !a.activeBodies.contains(f)},false});
      }
    }
    if (arg.getKind() == TemplateArgument::Declaration)
      a.reference(arg.getAsDecl(),contexts,systemContext(l.getLocation()));
    return RecursiveASTVisitor::TraverseTemplateArgumentLoc(l);
  }
  bool VisitNamedDecl(NamedDecl* d) {
    if (a.user(d->getLocation()) && !d->getDeclName().isEmpty()) names[d->getDeclName()].push_back(d);
    // A20: user code declaring in namespace std (other than the class and
    // variable specializations handled per class) can reach any class.
    if (a.bounded && a.globalFull.empty() && a.user(d->getLocation()) && !isa<ClassTemplateSpecializationDecl,VarTemplateSpecializationDecl>(d)) {
      bool specialization = false;
      for (const DeclContext* c = d->getDeclContext(); c; c = c->getParent()) {
        if (isa<ClassTemplateSpecializationDecl>(c)) { specialization = true; continue; }
        if (const auto* ns = dyn_cast<NamespaceDecl>(c); ns && !specialization && ns->getName() == "std" &&
            ns->getParent()->getRedeclContext()->isTranslationUnit()) a.globalFull = "user declaration in namespace std";
      }
    }
    bool explicitMember = false;
    if (const auto* v = dyn_cast<VarDecl>(d)) explicitMember = v->getTemplateSpecializationKind() == TSK_ExplicitSpecialization;
    else if (const auto* f = dyn_cast<FunctionDecl>(d)) explicitMember = f->getTemplateSpecializationKind() == TSK_ExplicitSpecialization;
    else if (const auto* r = dyn_cast<CXXRecordDecl>(d)) explicitMember = r->getTemplateSpecializationKind() == TSK_ExplicitSpecialization ||
                                                                         isa<ClassTemplatePartialSpecializationDecl>(r);
    else if (const auto* e = dyn_cast<EnumDecl>(d)) explicitMember = e->getTemplateSpecializationKind() == TSK_ExplicitSpecialization;
    else if (const auto* t = dyn_cast<RedeclarableTemplateDecl>(d)) explicitMember = t->isMemberSpecialization();
    if (explicitMember) for (const DeclContext* c = d->getDeclContext(); c; c = c->getParent())
      if (const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(c)) {
        const auto* primary = s->getSpecializedTemplate();
        while (const auto* from = primary->getInstantiatedFromMemberTemplate()) primary = from;
        a.memberSpecialized.insert(primary->getCanonicalDecl());
      }
    if (auto* f = dyn_cast<FunctionDecl>(d); f && a.user(f->getLocation())) a.functions.push_back(f);
    return true;
  }
  bool VisitIfStmt(IfStmt* s) {
    if (!s->isConstexpr() || !a.user(s->getIfLoc()) || !seen.insert(s).second) return true;
    int value = -1;
    bool patternOnly = false;
    for (auto* d : contexts) {
      if (const auto* f = dyn_cast<FunctionDecl>(d))
        patternOnly |= f->getDescribedFunctionTemplate() != nullptr && !f->isFunctionTemplateSpecialization();
      if (const auto* c = dyn_cast<CXXRecordDecl>(d)) patternOnly |= c->getDescribedClassTemplate() != nullptr;
    }
    if (!patternOnly && !s->getCond()->isValueDependent()) {
      auto live = s->getNondiscardedCase(a.ast);
      if (live) value = *live == s->getThen() ? 1 : 0;
    }
    a.groups[a.offset(s->getIfLoc())].push_back({s,contexts,value}); return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    if (rootSite(e->getExprLoc()) && !rootCallees.contains(e) && !a.user(e->getDecl()->getLocation())) {
      const auto* d = e->getDecl();
      if (const auto* v = dyn_cast<VarTemplateSpecializationDecl>(d))
        templateRoot(v->getSpecializedTemplate(),v,v->getTemplateArgs().asArray(),e->getExprLoc());
      else if (e->isInstantiationDependent()) {
        Analysis::Walk w; w.dependent = true;
        for (const auto& arg : e->template_arguments()) a.walkArgument(arg.getArgument(),Analysis::Role::unknown,w,0);
        const auto entity = Analysis::entityOf(d);
        root(w,a.operationRow(entity),d,entity,e->getExprLoc());
      } else if (isa<FunctionDecl,VarDecl>(d)) {
        // A function named without a call (a callable or its address), or a
        // variable: the classes of its type and arguments are not registered.
        Analysis::Walk w;
        a.walkType(cast<ValueDecl>(d)->getType(),Analysis::Role::unknown,w);
        if (const auto* f = dyn_cast<FunctionDecl>(d)) if (const auto* args = f->getTemplateSpecializationArgs())
          for (const auto& arg : args->asArray()) a.walkArgument(arg,Analysis::Role::unknown,w,0);
        root(w,nullptr,d,Analysis::entityOf(d),e->getExprLoc(),Analysis::entityOf(d) + (isa<FunctionDecl>(d) ? ": function reference" : ": variable"));
      }
    }
    auto origin = trace("member access",e->getExprLoc());
    a.reference(e->getDecl(),contexts,systemContext(e->getExprLoc()),false,!e->isInstantiationDependent());
    // Calls record their complete source in VisitCallExpr. An address use has
    // no deduction source; keep it conservatively if arguments are omitted.
    if (auto* f = dyn_cast<FunctionDecl>(e->getDecl()); f && e->hasExplicitTemplateArgs() &&
        !callCallees.contains(e)) site(f,e);
    return true;
  }
  bool VisitMemberExpr(MemberExpr* e) {
    if (rootSite(e->getExprLoc()) && !rootCallees.contains(e) && !a.user(e->getMemberDecl()->getLocation())) {
      // Naming a data member (pair::first) of a registered container applies
      // nothing to its elements; other member references are unregistered.
      const auto* owner = dyn_cast<CXXRecordDecl>(e->getMemberDecl()->getDeclContext());
      const auto entity = owner ? Analysis::entityOf(owner) : Analysis::entityOf(e->getMemberDecl());
      const auto* row = a.operationRow(entity);
      const bool wrapper = row && (row->kind == "container" || row->kind == "iterator") && !isa<FunctionDecl>(e->getMemberDecl());
      Analysis::Walk w;
      a.walkType(e->getBase()->getType()->isPointerType() ? e->getBase()->getType()->getPointeeType() : e->getBase()->getType(),
                 wrapper ? Analysis::Role::element : Analysis::Role::unknown,w);
      root(w,row,e->getMemberDecl(),entity,e->getExprLoc(),wrapper ? std::string{} : entity + ": member reference");
    }
    auto origin = trace("member access",e->getExprLoc());
    a.reference(e->getMemberDecl(),contexts,systemContext(e->getExprLoc()),false,!e->isInstantiationDependent()); return true;
  }
  // Non-user entities a dependent name can resolve to, also by ADL.
  std::set<std::string> lookupEntities(const UnresolvedLookupExpr* e) const {
    std::set<std::string> entities;
    for (const auto* d : e->decls()) if (!a.user(d->getLocation()) && !opaqueTrait(a,d->getUnderlyingDecl())) entities.insert(Analysis::entityOf(d->getUnderlyingDecl()));
    if (e->requiresADL() && e->getName().isIdentifier()) if (const auto* ns = standardNamespace())
      if (!ns->lookup(e->getName()).empty()) entities.insert(e->getName().getAsString());
    return entities;
  }
  // A dependent call: known arguments keep their roles, and a dependent
  // argument in a range or iterator position could be a user class, so the
  // hand-off fails closed (Codex review round 2).
  void dependentCallRoot(const std::string& entity, const Decl* referenced, const std::vector<const Expr*>& args, clang::SourceLocation l) {
    const auto* row = a.operationRow(entity);
    Analysis::Walk w; w.dependent = true;
    std::string failure;
    if (row && row->kind == "algorithm") {
      if (!row->role(args.size(),0) && !args.empty() && !row->roles.contains(args.size())) failure = entity + ": arity " + std::to_string(args.size());
      for (std::size_t i = 0; i < args.size(); ++i) {
        const auto* r = row->role(args.size(),i);
        const auto role = !r ? Analysis::Role::unknown : *r == OperationRole::element || *r == OperationRole::callable ? Analysis::Role::element :
            *r == OperationRole::range ? Analysis::Role::range : Analysis::Role::iterator;
        if (role != Analysis::Role::element && args[i]->isTypeDependent() && failure.empty())
          failure = entity + ": dependent " + std::string(Analysis::roleName(role)) + " argument";
        if (!args[i]->isTypeDependent()) a.walkType(args[i]->getType(),role,w);
      }
    } else {
      if (row && failure.empty()) failure = entity + ": not callable";
      for (const auto* arg : args) if (!arg->isTypeDependent()) a.walkType(arg->getType(),Analysis::Role::unknown,w);
    }
    root(w,row,referenced,entity,l,failure);
  }
  // A dependent member call (Codex review round 3): on a user class it is a
  // user call; on a registered container or iterator wrapper its arguments
  // are elements only when no member of that name is a template (else they
  // may be iterators); on any other or unknown object type it fails closed.
  void dependentMemberRoot(const Expr* callee, const std::vector<const Expr*>& args, clang::SourceLocation l) {
    QualType base; DeclarationName name; bool arrow = false;
    if (const auto* m = dyn_cast<UnresolvedMemberExpr>(callee)) { base = m->isImplicitAccess() ? QualType() : m->getBaseType(); name = m->getMemberName(); arrow = m->isArrow(); }
    else if (const auto* m = dyn_cast<CXXDependentScopeMemberExpr>(callee)) { base = m->isImplicitAccess() ? QualType() : m->getBaseType(); name = m->getMember(); arrow = m->isArrow(); }
    if (base.isNull()) return; // this->member: a member of the enclosing (user) class
    if (arrow) if (const auto* p = base->getAs<PointerType>()) base = p->getPointeeType();
    base = base.getNonReferenceType();
    const CXXRecordDecl* record = base->getAsCXXRecordDecl();
    const TemplateDecl* td = nullptr;
    if (const auto* spec = base->getAs<TemplateSpecializationType>()) td = spec->getTemplateName().getAsTemplateDecl();
    if (!record && td) if (const auto* c = dyn_cast<ClassTemplateDecl>(td)) record = c->getTemplatedDecl();
    if (record && a.user(record->getLocation())) return;
    if (const auto* inj = base->getAs<InjectedClassNameType>(); inj && a.user(inj->getDecl()->getLocation())) return;
    Analysis::Walk w; w.dependent = true;
    std::string entity = record ? Analysis::entityOf(record) : td ? Analysis::entityOf(td) : std::string("unknown object");
    const auto* row = record || td ? a.operationRow(entity) : nullptr;
    std::string failure;
    if (!record && !td) failure = "dependent member call on an unknown object type";
    else if (!row || (row->kind != "container" && row->kind != "iterator")) failure = entity + ": dependent member call";
    else {
      a.walkType(base,Analysis::Role::element,w);
      bool templated = false;
      if (const auto* definition = record ? record->getDefinition() : nullptr)
        for (const auto* d : definition->lookup(name)) templated |= isa<FunctionTemplateDecl>(d);
      else templated = true;
      if (templated && !row->forwarding.contains(name.getAsString()))
        for (const auto* arg : args) if (arg->isTypeDependent()) { failure = entity + "::" + name.getAsString() + ": dependent iterator argument"; break; }
      for (const auto* arg : args) if (!arg->isTypeDependent()) a.walkType(arg->getType(),templated ? Analysis::Role::iterator : Analysis::Role::element,w);
    }
    root(w,row,record ? static_cast<const Decl*>(record) : td,entity,l,failure);
  }
  bool VisitUnresolvedLookupExpr(UnresolvedLookupExpr* e) {
    if (rootSite(e->getExprLoc()) && !rootCallees.contains(e))
      for (const auto& entity : lookupEntities(e)) {
        Analysis::Walk w; w.dependent = true;
        root(w,a.operationRow(entity),nullptr,entity,e->getExprLoc());
      }
    auto origin = trace("call",e->getExprLoc());
    if (!systemContext(e->getExprLoc())) {
      for (const auto* d : e->decls()) a.reference(d,contexts,false);
      dependent(e->getName(),e->getExprLoc());
    }
    return true;
  }
  bool VisitUnresolvedMemberExpr(UnresolvedMemberExpr* e) {
    auto origin = trace("member access",e->getExprLoc());
    if (!systemContext(e->getExprLoc())) {
      for (const auto* d : e->decls()) a.reference(d,contexts,false);
      dependent(e->getMemberName(),e->getExprLoc());
    }
    return true;
  }
  bool VisitDependentScopeDeclRefExpr(DependentScopeDeclRefExpr* e) {
    auto origin = trace("member access",e->getExprLoc());
    dependent(e->getDeclName(),e->getExprLoc(),qualifierTemplate(e->getQualifier())); return true;
  }
  bool VisitCXXDependentScopeMemberExpr(CXXDependentScopeMemberExpr* e) {
    auto origin = trace("member access",e->getExprLoc());
    dependent(e->getMember(),e->getExprLoc()); return true;
  }
  bool VisitCXXUnresolvedConstructExpr(CXXUnresolvedConstructExpr* e) {
    attempt(ctadAttempt(static_cast<const Expr*>(e)));
    auto origin = trace("construction or destruction",e->getExprLoc());
    if (const auto* t = e->getTypeAsWritten()->getAs<TemplateSpecializationType>())
      a.reference(t->getTemplateName().getAsTemplateDecl(),contexts,systemContext(e->getExprLoc()));
    return true;
  }
  bool VisitCallExpr(CallExpr* e) {
    if (rootSite(e->getExprLoc())) {
      const auto* callee = e->getCallee() ? e->getCallee()->IgnoreParenImpCasts() : nullptr;
      if (const auto* f = e->getDirectCallee(); f && !a.user(f->getLocation())) {
        rootCallees.insert(callee);
        std::vector<const Expr*> args(e->arg_begin(),e->arg_end());
        const Expr* object = nullptr;
        const NamedDecl* cpo = nullptr;
        if (const auto* member = dyn_cast<CXXMemberCallExpr>(e)) object = member->getImplicitObjectArgument();
        else if (const auto* op = dyn_cast<CXXOperatorCallExpr>(e); op && isa<CXXMethodDecl>(f) && !args.empty()) {
          object = args.front(); args.erase(args.begin());
          // A customization point object is named by its variable.
          if (op->getOperator() == OO_Call)
            if (const auto* r = dyn_cast<DeclRefExpr>(object->IgnoreParenImpCasts()); r && isa<VarDecl>(r->getDecl()) && !a.user(r->getDecl()->getLocation())) {
              cpo = r->getDecl(); object = nullptr;
            }
        }
        callRoot(f,callee,args,object,cpo,e->getExprLoc());
      } else if (!f && e->isTypeDependent()) {
        // A dependent call through a non-user function object or function,
        // or a dependent name that can resolve to one (also by ADL).
        std::vector<const Expr*> args(e->arg_begin(),e->arg_end());
        if (const auto* r = dyn_cast_or_null<DeclRefExpr>(callee); r && !a.user(r->getDecl()->getLocation()) && !opaqueTrait(a,r->getDecl())) {
          // A function object's call operator receives the object first.
          if (isa<CXXOperatorCallExpr>(e) && !args.empty()) args.erase(args.begin());
          dependentCallRoot(Analysis::entityOf(r->getDecl()),r->getDecl(),args,e->getExprLoc());
          rootCallees.insert(r);
        } else if (const auto* u = dyn_cast_or_null<UnresolvedLookupExpr>(callee)) {
          for (const auto& entity : lookupEntities(u)) dependentCallRoot(entity,nullptr,args,e->getExprLoc());
          rootCallees.insert(u);
        } else if (isa_and_nonnull<UnresolvedMemberExpr,CXXDependentScopeMemberExpr>(callee)) dependentMemberRoot(callee,args,e->getExprLoc());
      }
    }
    auto origin = trace(e->getDirectCallee() && e->getDirectCallee()->isImplicit() ? "implicit special member" : "call",e->getExprLoc());
    callCallees.insert(e->getCallee()->IgnoreParenImpCasts());
    auto* f = e->getDirectCallee();
    a.reference(f,contexts,systemContext(e->getExprLoc()),false,!e->isInstantiationDependent()); site(f,e->getCallee(),e); return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) {
    if (rootSite(e->getExprLoc()) && !a.user(e->getConstructor()->getParent()->getLocation())) {
      std::vector<const Expr*> args(e->arg_begin(),e->arg_end());
      callRoot(e->getConstructor(),nullptr,args,nullptr,nullptr,e->getExprLoc());
    }
    auto origin = trace(e->getConstructor()->isImplicit() ? "implicit special member" : "construction or destruction",e->getExprLoc());
    a.reference(e->getConstructor(),contexts,systemContext(e->getExprLoc()),false,!e->isInstantiationDependent()); return true;
  }
  bool VisitRecordTypeLoc(RecordTypeLoc l) {
    auto origin = trace("element type",l.getBeginLoc());
    a.reference(l.getDecl(),contexts,systemContext(l.getBeginLoc()),true); return true;
  }
  bool VisitCXXDeductionGuideDecl(CXXDeductionGuideDecl* d) {
    // After deduction Clang may replace the variable's placeholder TypeLoc.
    // The selected guide still identifies the deduced specialization. Record
    // it even if a separate explicit use names the very same specialization.
    if (d->isUsed()) if (const auto* r = d->getReturnType()->getAsCXXRecordDecl()) {
      a.classDeductions.insert(r->getCanonicalDecl());
      auto& guides = a.usedGuides[r->getCanonicalDecl()];
      if (std::find(guides.begin(),guides.end(),d) == guides.end()) guides.push_back(d);
    }
    return true;
  }
  void attempt(std::optional<CtadAttempt> c) {
    if (!c) return;
    a.ctadMatched.insert(c->placeholder.getOpaqueData());
    // The judge's system headers are not the parse's: no provenance there.
    if (systemContext(c->range.getBegin())) c->unsupported = "system code";
    // Patterns are certified through their instances, which are visited too.
    if (c->deduced.isNull() || c->deduced->isDependentType()) return;
    const auto* record = c->deduced->getAsCXXRecordDecl();
    if (!record) return;
    c->contexts = contexts;
    const auto index = a.ctad.size();
    a.ctadNodes.emplace(c->node,index);
    a.ctadSites[record->getCanonicalDecl()].push_back(index);
    a.ctad.push_back(std::move(*c));
  }
  bool VisitVarDecl(VarDecl* d) { attempt(ctadAttempt(static_cast<const Decl*>(d))); return true; }
  bool VisitCXXFunctionalCastExpr(CXXFunctionalCastExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitCXXTemporaryObjectExpr(CXXTemporaryObjectExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitCXXNewExpr(CXXNewExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitDeducedTemplateSpecializationTypeLoc(DeducedTemplateSpecializationTypeLoc l) {
    a.ctadPlaceholders.emplace(l.getOpaqueData(),std::pair{l.getTypePtr()->getTemplateName().getAsTemplateDecl(),l.getTypePtr()->getDeducedType()});
    return true;
  }
  // Closure identity is per LambdaExpr node: an instantiated lambda is a
  // different node in each enclosing specialization.
  unsigned excluded = 0, requiresDepth = 0;
  bool templateHead(const LambdaExpr* e) const { return templateHead(e->getBeginLoc()); }
  bool templateHead(clang::SourceLocation at) const {
    if (at.isInvalid()) return false;
    const auto within = [&](SourceRange r) { return r.isValid() && a.sm.isPointWithin(at,r.getBegin(),r.getEnd()); };
    const auto list = [&](const TemplateParameterList* params) {
      return params && (within(params->getSourceRange()) || (params->getRequiresClause() && within(params->getRequiresClause()->getSourceRange())));
    };
    for (const auto* d : contexts) {
      if (const auto* f = dyn_cast<FunctionDecl>(d)) {
        if (const auto c = f->getTrailingRequiresClause(); c && within(c.ConstraintExpr->getSourceRange())) return true;
        if (const auto* t = f->getDescribedFunctionTemplate(); t && list(t->getTemplateParameters())) return true;
        for (const auto* params : f->getTemplateParameterLists()) if (list(params)) return true;
      }
      if (const auto* t = dyn_cast<TemplateDecl>(d); t && list(t->getTemplateParameters())) return true;
      if (const auto* r = dyn_cast<CXXRecordDecl>(d)) {
        if (const auto* t = r->getDescribedClassTemplate(); t && list(t->getTemplateParameters())) return true;
        if (const auto* p = dyn_cast<ClassTemplatePartialSpecializationDecl>(r); p && list(p->getTemplateParameters())) return true;
      }
    }
    return false;
  }
  bool VisitLambdaExpr(LambdaExpr* e) {
    if (excluded || templateHead(e)) a.excludedLambdas.insert(e); else a.admittedLambdas.insert(e);
    return true;
  }
  struct Excluded {
    unsigned& count;
    explicit Excluded(unsigned& n) : count(n) { ++count; }
    ~Excluded() { --count; }
  };
  bool TraverseDecltypeTypeLoc(DecltypeTypeLoc l, bool qualifier) { Excluded x(excluded); return RecursiveASTVisitor::TraverseDecltypeTypeLoc(l,qualifier); }
  bool TraverseTypeOfExprTypeLoc(TypeOfExprTypeLoc l, bool qualifier) { Excluded x(excluded); return RecursiveASTVisitor::TraverseTypeOfExprTypeLoc(l,qualifier); }
  bool TraverseDecltypeType(DecltypeType* t, bool qualifier) { Excluded x(excluded); return RecursiveASTVisitor::TraverseDecltypeType(t,qualifier); }
  bool TraverseTypeOfExprType(TypeOfExprType* t, bool qualifier) { Excluded x(excluded); return RecursiveASTVisitor::TraverseTypeOfExprType(t,qualifier); }
  // Children are traversed at once (no data-recursion queue) inside the scope.
  bool TraverseUnaryExprOrTypeTraitExpr(UnaryExprOrTypeTraitExpr* e, DataRecursionQueue* = nullptr) { Excluded x(excluded); return RecursiveASTVisitor::TraverseUnaryExprOrTypeTraitExpr(e,nullptr); }
  bool TraverseCXXNoexceptExpr(CXXNoexceptExpr* e, DataRecursionQueue* = nullptr) { Excluded x(excluded); return RecursiveASTVisitor::TraverseCXXNoexceptExpr(e,nullptr); }
  bool TraverseCXXTypeidExpr(CXXTypeidExpr* e, DataRecursionQueue* = nullptr) { Excluded x(excluded); return RecursiveASTVisitor::TraverseCXXTypeidExpr(e,nullptr); }
  bool TraverseRequiresExpr(RequiresExpr* e, DataRecursionQueue* = nullptr) { Excluded x(excluded), r(requiresDepth); return RecursiveASTVisitor::TraverseRequiresExpr(e,nullptr); }
  bool TraverseConceptSpecializationExpr(ConceptSpecializationExpr* e, DataRecursionQueue* = nullptr) { Excluded x(excluded); return RecursiveASTVisitor::TraverseConceptSpecializationExpr(e,nullptr); }
  void finishCtad() {
    for (const auto& [placeholder,named] : a.ctadPlaceholders) {
      if (a.ctadMatched.contains(placeholder)) continue;
      const auto& [td,deduced] = named;
      if (!deduced.isNull() && !deduced->isDependentType()) {
        if (const auto* r = deduced->getAsCXXRecordDecl()) a.ctadUnaccounted.insert(r->getCanonicalDecl());
      } else if (td && !isa<TemplateTemplateParmDecl>(td)) a.ctadUnaccounted.insert(td->getCanonicalDecl());
    }
  }
  bool VisitTemplateSpecializationTypeLoc(TemplateSpecializationTypeLoc l) {
    const auto* t = l.getTypePtr();
    auto* td = t->getTemplateName().getAsTemplateDecl();
    auto origin = trace("template argument of a system template",l.getBeginLoc(),td && !a.user(td->getLocation()) ? td : nullptr);
    const auto* record = t->getAsCXXRecordDecl();
    a.reference(record ? static_cast<const Decl*>(record) : td,contexts,systemContext(l.getBeginLoc()),true);
    // Written system references to a user template may compute new arguments.
    if (systemContext(l.getBeginLoc()) && td && a.user(td->getLocation())) a.seed(td);
    if (const auto* dependentName = t->getTemplateName().getAsDependentTemplateName())
      if (const auto* identifier = dependentName->getName().getIdentifier())
        dependent(const_cast<IdentifierInfo*>(identifier),l.getBeginLoc());
    if (!td) return true;
    {
      const bool savedRoot = a.rootEdge;
      a.rootEdge = !systemContext(l.getBeginLoc());
      if (!a.user(td->getLocation()) && !opaqueTrait(a,td)) for (const auto& arg : t->template_arguments()) a.argumentSystem(arg);
      a.rootEdge = savedRoot;
    }
    if (rootSite(l.getBeginLoc())) {
      if (!a.user(td->getLocation())) templateRoot(td,t->getAsCXXRecordDecl(),t->template_arguments(),l.getBeginLoc());
      else if (isa<TypeAliasTemplateDecl>(td)) aliasRoot(l.getType(),l.getBeginLoc());
    }
    if (const auto* r = t->getAsCXXRecordDecl()) {
      a.reference(r,contexts,systemContext(l.getBeginLoc()),true);
      // Clang synthesizes source-less current-class types in instantiated
      // constructor signatures (including constructor templates). They refer
      // to the enclosing instance; they do not instantiate it. Never treat
      // their fabricated argument TypeLocs as a new written use. An explicit
      // self-specialization, even one with equal folded arguments, still counts.
      if (l.getBeginLoc().isInvalid() && a.currentSpecialization(l.getType(),contexts)) return true;
      Site s; s.contexts = contexts;
      if (isa<TypeAliasTemplateDecl>(td)) s.alias = t;
      if (a.constrainedAnalysis && a.user(l.getBeginLoc())) {
        const auto at = a.offset(l.getBeginLoc());
        if (l.getType()->isDependentType() && a.currentSpecialization(l.getType(),contexts)) a.currentClassSites.insert(at);
        s.currentSpecialization = a.currentClassSites.contains(at);
      }
      for (unsigned i = 0; i < l.getNumArgs(); ++i) s.arguments.push_back(l.getArgLoc(i));
      a.sites[r->getCanonicalDecl()].push_back(std::move(s));
    }
    return true;
  }
  bool VisitTemplateSpecializationType(TemplateSpecializationType* t) {
    a.classUse(QualType(t,0),contexts);
    // Some implicit/default argument types have no TypeLoc. Their enclosing
    // declarations still own the same dependency edges as written types.
    const auto location = contexts.empty() ? clang::SourceLocation{} : contexts.back()->getLocation();
    const auto* td = t->getTemplateName().getAsTemplateDecl();
    auto origin = trace("template argument of a system template",location,td && !a.user(td->getLocation()) ? td : nullptr);
    // A substituted Type without written arguments only adds R. S3 requires
    // a named template, as recorded by its TypeLoc or dependent-name edge.
    a.reference(t->getAsCXXRecordDecl() ? static_cast<const Decl*>(t->getAsCXXRecordDecl()) : td,contexts,false,true);
    if (systemContext(location)) a.record(t->getAsCXXRecordDecl());
    const bool savedRoot = a.rootEdge;
    a.rootEdge = !systemContext(location);
    if (td && !a.user(td->getLocation()) && !opaqueTrait(a,td)) for (const auto& arg : t->template_arguments()) a.argumentSystem(arg);
    a.rootEdge = savedRoot;
    if (td && !a.user(td->getLocation()) && rootSite(location)) templateRoot(td,t->getAsCXXRecordDecl(),t->template_arguments(),location);
    if (const auto* dependentName = t->getTemplateName().getAsDependentTemplateName())
      if (const auto* identifier = dependentName->getName().getIdentifier())
        dependent(const_cast<IdentifierInfo*>(identifier),location);
    return true;
  }
  bool VisitDependentNameType(DependentNameType* t) {
    auto origin = trace("element type",contexts.empty() ? clang::SourceLocation{} : contexts.back()->getLocation());
    if (const auto* identifier = t->getIdentifier())
      dependent(const_cast<IdentifierInfo*>(identifier),contexts.empty() ? clang::SourceLocation{} : contexts.back()->getLocation());
    return true;
  }
  bool VisitTypeLoc(TypeLoc l) {
    a.classUse(l.getType(),contexts);
    auto origin = trace("element type",l.getBeginLoc());
    // Covers elaborated, typedef and injected-class-name spellings as well.
    if (const auto* r = l.getType()->getAsCXXRecordDecl())
      a.reference(r,contexts,systemContext(l.getBeginLoc()),true);
    return true;
  }
  void specializedClass(const ClassTemplateDecl* primary) {
    while (const auto* from = primary->getInstantiatedFromMemberTemplate()) primary = from;
    a.specializedClasses.insert(primary->getCanonicalDecl());
  }
  bool VisitClassTemplateDecl(ClassTemplateDecl* d) {
    if (d->isMemberSpecialization()) specializedClass(d);
    return true;
  }
  bool VisitClassTemplateSpecializationDecl(ClassTemplateSpecializationDecl* d) {
    // Collect from the whole TU, including declarations after a lookup and
    // specializations of a member template in other enclosing instances.
    if (isa<ClassTemplatePartialSpecializationDecl>(d) || d->isExplicitSpecialization()) {
      specializedClass(d->getSpecializedTemplate());
    }
    auto origin = trace("template argument of a system template",d->getLocation(),d->getSpecializedTemplate());
    if (!a.user(d->getSpecializedTemplate()->getLocation())) {
      if (!opaqueTrait(a,d)) for (const auto& arg : d->getTemplateArgs().asArray()) a.argumentSystem(arg);
      if (a.user(d->getLocation())) { a.record(d); a.seed(d); userSpecialization(d->getTemplateArgs().asArray()); } // S4, including unused specializations.
    }
    return true;
  }
  // A20: a user specialization of a non-user template (std::hash<C>,
  // tuple_size<C>, ...) lets library code apply anything to C.
  void userSpecialization(llvm::ArrayRef<TemplateArgument> args) {
    if (!a.bounded) return;
    Analysis::Walk w;
    for (const auto& arg : args) a.walkArgument(arg,Analysis::Role::unknown,w,0);
    for (const auto& [r,role] : w.classes) a.userSpecializations.insert(r);
    if ((w.dependent || w.templateTemplate) && a.globalFull.empty()) a.globalFull = "user partial specialization of a standard template";
  }
  bool VisitVarTemplateSpecializationDecl(VarTemplateSpecializationDecl* d) {
    if (a.user(d->getLocation()) && !a.user(d->getSpecializedTemplate()->getLocation())) { a.seed(d); userSpecialization(d->getTemplateArgs().asArray()); } // S4
    return true;
  }
  const NamespaceDecl* standardNamespace() const {
    for (const auto* d : a.ast.getTranslationUnitDecl()->lookup(&a.ast.Idents.get("std")))
      if (const auto* ns = dyn_cast<NamespaceDecl>(d)) return ns;
    return nullptr;
  }
};
struct Portable {
  Analysis& a;
  bool category = false, pure = false, categoryOnly = true, arithmetic = false, sizeOperand = false, opaque = false;
  // Only pattern checking can defer dependent static-member lookup. Every
  // valued/substituted expression must resolve and certify the actual member.
  bool deferMembers = false;
  // Identifier locations survive substitution and keep deferred lookups out
  // of the broader enumerator/variable whitelist.
  std::set<unsigned> deferredMembers;
  // Deferred lookups certified per member (§4.7 per-member argument rule):
  // the pattern member every instance must resolve to.
  std::map<unsigned,const Decl*> deferredPatterns;
  std::string reason;
  std::set<const Decl*> locals, parameters;
  explicit Portable(Analysis& x) : a(x) {}
  bool fail(std::string s) { if (reason.empty()) reason = "not portable: " + std::move(s); return false; }
  // Successful declaration proofs retain their parameter dependencies in this
  // classifier. Context is part of the key; no folded value is cached.
  using Proof = std::tuple<const Decl*,unsigned,bool,bool,bool,bool,bool,bool,bool,const Type*>;
  const Type* aliasContext = nullptr;
  std::map<const Type*,QualType> substitutions;
  std::set<Proof> active;
  // Completed proofs with the parameters they recorded: a reused proof
  // replays them, so a record is exact even after the set was narrowed
  // (per-member argument rule).
  std::map<Proof,std::set<const Decl*>> completed;
  unsigned nodes = 0, depth = 0;
  struct Budget {
    Portable& p;
    bool ok;
    explicit Budget(Portable& x) : p(x), ok(++p.nodes <= 16384 && p.depth < 192) {
      ++p.depth;
      if (!ok) p.reason = "not portable: analysis budget";
    }
    ~Budget() { --p.depth; }
    explicit operator bool() const { return ok; }
  };
  template<class F> bool proof(const Decl* d, unsigned kind, F check) {
    Budget budget(*this); if (!budget) return false;
    const Proof key{d,kind,category,a.model.discardedArmsTargetEqual,arithmetic,sizeOperand,pure,opaque,deferMembers,aliasContext};
    if (const auto found = completed.find(key); found != completed.end()) {
      parameters.insert(found->second.begin(),found->second.end());
      return true;
    }
    if (!active.insert(key).second) return fail("certification cycle");
    auto outer = std::move(parameters); parameters.clear();
    const bool ok = check();
    active.erase(key);
    if (ok) completed.emplace(key,parameters);
    parameters.insert(outer.begin(),outer.end());
    return ok;
  }
  // Runs f with an empty parameter record; returns what f recorded (nullopt
  // if f failed) and leaves the outer record unchanged.
  template<class F> std::optional<std::set<const Decl*>> capture(F f) {
    auto outer = std::move(parameters); parameters.clear();
    const bool ok = f();
    auto recorded = std::move(parameters);
    parameters = std::move(outer);
    if (!ok) return std::nullopt;
    return recorded;
  }
  bool integer(QualType t) {
    const bool saved = arithmetic; arithmetic = true;
    const bool ok = type(t);
    arithmetic = saved;
    if (!ok) return false;
    if (t->isDependentType()) return true;
    return resolvedInteger(t);
  }
  bool sourceInteger(const TypeSourceInfo* info) {
    const bool saved = arithmetic; arithmetic = true;
    const bool ok = sourceType(info);
    arithmetic = saved;
    return ok && integer(info->getType().getNonReferenceType());
  }
  bool resolvedInteger(QualType t) {
    if (t.isNull()) return fail("type");
    const auto* b = t->getAs<BuiltinType>();
    if (!b || !b->isInteger()) return fail("integer type");
    switch (b->getKind()) {
    case BuiltinType::Bool: case BuiltinType::Int: case BuiltinType::UInt:
    case BuiltinType::LongLong: case BuiltinType::ULongLong:
    case BuiltinType::Char8: case BuiltinType::Char16: case BuiltinType::Char32: return true;
    case BuiltinType::Short: case BuiltinType::UShort: case BuiltinType::Long: case BuiltinType::ULong:
    case BuiltinType::SChar: case BuiltinType::UChar:
      return a.model.discardedArmsTargetEqual || fail("integer width");
    default: return fail("extended or character type");
    }
  }
  bool argument(const TemplateArgument& arg) {
    switch (arg.getKind()) {
    case TemplateArgument::Type: {
      const bool savedArithmetic = arithmetic, savedSize = sizeOperand;
      arithmetic = sizeOperand = false;
      const bool ok = type(arg.getAsType());
      arithmetic = savedArithmetic; sizeOperand = savedSize; return ok;
    }
    case TemplateArgument::Expression: return expr(arg.getAsExpr());
    case TemplateArgument::Integral: return arg.getIntegralType()->isEnumeralType() ? type(arg.getIntegralType()) : integer(arg.getIntegralType());
    case TemplateArgument::NullPtr: return true;
    case TemplateArgument::Pack:
      for (const auto& x : arg.pack_elements()) if (!argument(x)) return false;
      return true;
    default: return fail("template argument");
    }
  }
  QualType bindingType(QualType t) {
    Budget budget(*this); if (!budget) return {};
    // Binding is structural, not a certificate: sourceLoc still checks the
    // original spelling. Peel sugar (including qualified/elaborated spellings)
    // on either side, but preserve template specializations for argument and
    // alias provenance. Never canonicalize away their defaulted arguments.
    if (t.isNull() || isa<TemplateSpecializationType>(t.getTypePtr())) return t;
    const auto desugared = t.getSingleStepDesugaredType(a.ast);
    return desugared == t ? t : bindingType(desugared);
  }
  bool bindTypes(QualType written, QualType instantiated) {
    Budget budget(*this); if (!budget) return false;
    if (written.isNull() || instantiated.isNull() || written == instantiated) return true;
    written = bindingType(written);
    if (written.isNull()) return false;
    const auto* w = written.getTypePtr();
    // Only resolve forms whose original spelling sourceLoc certifies. In
    // particular a folded decltype/auto must not bypass the type whitelist.
    if (isa<TemplateSpecializationType,DependentNameType,TemplateTypeParmType>(w))
      substitutions[w] = instantiated;
    // Retain the replacement's original sugar above: a member typedef carries
    // an enclosing specialization whose selection must still be certified.
    instantiated = bindingType(instantiated);
    if (instantiated.isNull()) return false;
    const auto* i = instantiated.getTypePtr();
    if (const auto* ws = dyn_cast<TemplateSpecializationType>(w)) {
      const auto* is = dyn_cast<TemplateSpecializationType>(i);
      if (!is || ws->getTemplateName() != is->getTemplateName()) return true;
      const auto wa = ws->template_arguments(), ia = is->template_arguments();
      for (unsigned n = 0; n < std::min(wa.size(),ia.size()); ++n) {
        // Expansion arity is not positional: a later written argument must
        // never borrow a pack element's type as its source certificate.
        if (wa[n].isPackExpansion()) break;
        if (!bindArguments(wa[n],ia[n])) return false;
      }
    } else if (const auto* wp = dyn_cast<PointerType>(w)) {
      if (const auto* ip = dyn_cast<PointerType>(i)) return bindTypes(wp->getPointeeType(),ip->getPointeeType());
    } else if (const auto* wr = dyn_cast<ReferenceType>(w)) {
      if (const auto* ir = dyn_cast<ReferenceType>(i)) return bindTypes(wr->getPointeeType(),ir->getPointeeType());
    } else if (const auto* wa = dyn_cast<ArrayType>(w)) {
      if (const auto* ia = dyn_cast<ArrayType>(i)) return bindTypes(wa->getElementType(),ia->getElementType());
    }
    return true;
  }
  bool bindArguments(const TemplateArgument& written, const TemplateArgument& instantiated) {
    Budget budget(*this); if (!budget) return false;
    if (written.getKind() != instantiated.getKind()) return true;
    if (written.getKind() == TemplateArgument::Type) return bindTypes(written.getAsType(),instantiated.getAsType());
    else if (written.getKind() == TemplateArgument::Pack) {
      const auto wa = written.pack_elements(), ia = instantiated.pack_elements();
      for (unsigned n = 0; n < std::min(wa.size(),ia.size()); ++n) {
        // Expansion arity is not positional: a later written argument must
        // never borrow a pack element's type as its source certificate.
        if (wa[n].isPackExpansion()) break;
        if (!bindArguments(wa[n],ia[n])) return false;
      }
    }
    return true;
  }
  bool sourceType(const TypeSourceInfo* info) {
    Budget budget(*this); if (!budget) return false;
    if (!info) return fail("type provenance unavailable");
    return sourceLoc(info->getTypeLoc());
  }
  bool sourceLoc(TypeLoc first) {
    Budget budget(*this); if (!budget) return false;
    if (first.isNull() || first.getBeginLoc().isInvalid()) return fail("type provenance unavailable");
    for (auto loc = first; !loc.isNull(); loc = loc.getNextTypeLoc()) {
      if (++nodes > 16384) { reason = "not portable: analysis budget"; return false; }
      if (a.macro(loc.getSourceRange())) return fail("macro");
      if (const auto r = a.range(loc.getSourceRange()); r && a.crosses(*r)) return fail("macro");
      NestedNameSpecifierLoc qualifier;
      bool valueType = false;
      if (auto l = loc.getAs<TypedefTypeLoc>(); !l.isNull()) { qualifier = l.getQualifierLoc(); valueType = l.getDecl()->getName() == "value_type"; }
      else if (auto l = loc.getAs<UsingTypeLoc>(); !l.isNull()) qualifier = l.getQualifierLoc();
      else if (auto l = loc.getAs<TagTypeLoc>(); !l.isNull()) qualifier = l.getQualifierLoc();
      else if (auto l = loc.getAs<DependentNameTypeLoc>(); !l.isNull()) { qualifier = l.getQualifierLoc(); valueType = l.getTypePtr()->getIdentifier()->getName() == "value_type"; }
      else if (auto l = loc.getAs<TemplateSpecializationTypeLoc>(); !l.isNull()) qualifier = l.getQualifierLoc();
      if (qualifier) {
        const bool saved = opaque; if (valueType) opaque = true;
        const bool ok = sourceQualifier(qualifier) && (!valueType || elementInput(qualifier.getAsTypeLoc().getType()));
        opaque = saved; if (!ok) return false;
      }
      if (auto spec = loc.getAs<TemplateSpecializationTypeLoc>(); !spec.isNull()) {
        templateName(spec.getTypePtr()->getTemplateName());
        const auto* td = spec.getTypePtr()->getTemplateName().getAsTemplateDecl();
        const auto* row = registry(td);
        if (td && !a.user(td->getLocation()) && !row) return fail("library trait " + td->getNameAsString());
        const bool saved = category; if (row) category = row->classifier == "category";
        const bool savedOpaque = opaque;
        if (row && row->classifier != "container") opaque = row->classifier == "element";
        if (const auto* alias = dyn_cast_or_null<TypeAliasTemplateDecl>(td); alias && projectsElement(alias->getTemplatedDecl()->getUnderlyingType())) opaque = true;
        bool ok = true;
        for (unsigned i = 0; i < spec.getNumArgs(); ++i) {
          auto arg = spec.getArgLoc(i);
          if (row && row->classifier == "container" && i == 1 &&
              (row->name == "vector" || row->name == "deque")) {
            const auto* info = arg.getTypeSourceInfo();
            auto allocator = info ? info->getTypeLoc().getAs<TemplateSpecializationTypeLoc>() : TemplateSpecializationTypeLoc{};
            if (allocator.isNull() || allocator.getNumArgs() != 1 || !written(allocator.getArgLoc(0)) ||
                a.macro(allocator.getSourceRange())) ok = fail("container allocator provenance");
          } else if (row && row->name == "iter_value_t") {
            const auto* info = arg.getTypeSourceInfo();
            auto iterator = info ? info->getTypeLoc().getAs<TemplateSpecializationTypeLoc>() : TemplateSpecializationTypeLoc{};
            if (iterator.isNull() || iterator.getNumArgs() != 1 || !written(iterator.getArgLoc(0)) ||
                a.macro(iterator.getSourceRange())) ok = fail("element iterator provenance");
          } else if (row && row->classifier == "container" && i == 1 && (row->name == "array" || row->name == "span")) {
            const Expr* extent = arg.getArgument().getKind() == TemplateArgument::Integral ? arg.getSourceIntegralExpression() : arg.getSourceExpression();
            if (!extentExpression(extent)) ok = false;
          } else if (!written(arg)) ok = false;
          if (!ok) break;
        }
        if (ok && td && a.user(td->getLocation())) {
          unsigned supplied = spec.getNumArgs();
          bool expansion = false;
          for (unsigned i = 0; i < spec.getNumArgs(); ++i) expansion |= spec.getArgLoc(i).getArgument().isPackExpansion();
          if (expansion) {
            // A written T... is one TypeLoc but may fill several parameters.
            // The alias expansion supplies the arity, while defaults are still
            // certified from their declarations, never from folded arguments.
            const auto found = substitutions.find(spec.getTypePtr());
            const auto resolved = found == substitutions.end() ? QualType{} : bindingType(found->second);
            const auto* actual = dyn_cast_or_null<TemplateSpecializationType>(resolved.getTypePtrOrNull());
            if (!actual || actual->getTemplateName() != spec.getTypePtr()->getTemplateName())
              return fail("alias expansion arity unavailable");
            supplied = 0;
            for (const auto& arg : actual->template_arguments()) {
              if (arg.isPackExpansion() || arg.isDependent()) return fail("alias expansion arity unavailable");
              if (arg.getIsDefaulted()) break;
              ++supplied;
            }
          }
          ok = defaults(td,supplied);
        }
        category = saved; opaque = savedOpaque; if (!ok) return false;
      }
      if (auto array = loc.getAs<ArrayTypeLoc>(); !array.isNull() && array.getSizeExpr() && !expr(array.getSizeExpr())) return false;
    }
    return type(first.getType());
  }
  bool defaults(const TemplateDecl* td, unsigned supplied) {
    Budget budget(*this); if (!budget) return false;
    const auto* params = td->getTemplateParameters();
    for (unsigned i = supplied; i < params->size(); ++i) {
      const auto* p = params->getParam(i);
      if (p->isTemplateParameterPack()) continue;
      if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) {
        if (!written(t->getDefaultArgument())) return false;
      } else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) {
        if (!written(n->getDefaultArgument())) return false;
      } else return fail("argument provenance unavailable");
    }
    return true;
  }
  bool written(const TemplateArgumentLoc& arg) {
    Budget budget(*this); if (!budget) return false;
    if (a.macro(arg.getSourceRange())) return fail("macro");
    if (auto r = a.range(arg.getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (arg.getArgument().getKind() == TemplateArgument::Type) {
      const bool savedArithmetic = arithmetic, savedSize = sizeOperand;
      arithmetic = sizeOperand = false;
      const bool ok = sourceType(arg.getTypeSourceInfo());
      arithmetic = savedArithmetic; sizeOperand = savedSize; return ok;
    }
    if (arg.getArgument().getKind() == TemplateArgument::Expression) return expr(arg.getSourceExpression());
    if (arg.getArgument().getKind() == TemplateArgument::Integral) return expr(arg.getSourceIntegralExpression());
    if (arg.getArgument().getKind() == TemplateArgument::NullPtr) return expr(arg.getSourceNullPtrExpression());
    return fail("argument provenance unavailable");
  }
  const PortableTrait* registry(const NamedDecl* d) const {
    if (!d || a.user(d->getLocation())) return nullptr;
    const DeclContext* c = d->getDeclContext();
    std::string prefix;
    while (c && !c->isTranslationUnit()) {
      const auto* n = dyn_cast<NamespaceDecl>(c);
      if (!n) return nullptr;
      if (n->getName() == "std") {
        const auto* row = embeddedPortableTraits().find(a.model.dialect,prefix + d->getNameAsString(),a.model.discardedArmsTargetEqual);
        return row && row->classifier != "opaque" ? row : nullptr;
      }
      if (n->getName() == "ranges" && prefix.empty()) prefix = "ranges::";
      else if (!n->isInline()) return nullptr;
      c = c->getParent();
    }
    return nullptr;
  }
  bool traitSpelling(const NamedDecl* d, llvm::ArrayRef<TemplateArgumentLoc> args) {
    const auto* row = registry(d);
    if (!row) return fail("library trait " + d->getNameAsString());
    const bool saved = category; category = row->classifier == "category";
    const bool savedOpaque = opaque; opaque = false;
    bool ok = true;
    for (const auto& arg : args) if (!written(arg)) { ok = false; break; }
    category = saved; opaque = savedOpaque; return ok;
  }
  bool projectsElement(QualType t) {
    Budget budget(*this); if (!budget) return false;
    const auto* spec = dyn_cast<TemplateSpecializationType>(t.getTypePtr());
    const auto* td = spec ? spec->getTemplateName().getAsTemplateDecl() : nullptr;
    if (const auto* row = registry(td)) return row->classifier == "element";
    if (const auto* alias = dyn_cast_or_null<TypeAliasTemplateDecl>(td))
      return projectsElement(alias->getTemplatedDecl()->getUnderlyingType());
    return false;
  }
  bool extentExpression(const Expr* e) {
    // The registry certifies the library primary's conversion to size_t.
    // Inspect its original expression, retaining explicit casts and sizeof.
    while (e) {
      if (const auto* c = dyn_cast<ConstantExpr>(e)) e = c->getSubExpr();
      else if (const auto* c = dyn_cast<ImplicitCastExpr>(e)) e = c->getSubExpr();
      else break;
    }
    return expr(e);
  }
  bool container(const NamedDecl* d, llvm::ArrayRef<TemplateArgument> args) {
    if (!opaque) return fail("opaque container property");
    if (args.empty() || args[0].getKind() != TemplateArgument::Type || !argument(args[0])) return false;
    if (d->getName() == "vector" || d->getName() == "deque") {
      if (args.size() == 1) return true; // The registered primary's default allocator.
      if (args.size() != 2 || args[1].getKind() != TemplateArgument::Type) return fail("container allocator");
      const auto* alloc = args[1].getAsType()->getAs<TemplateSpecializationType>();
      const auto* record = args[1].getAsType()->getAsCXXRecordDecl();
      const auto* spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(record);
      const auto* allocator = alloc ? alloc->getTemplateName().getAsTemplateDecl() : spec ? spec->getSpecializedTemplate() : nullptr;
      const auto* ns = allocator ? dyn_cast<NamespaceDecl>(allocator->getDeclContext()) : nullptr;
      const auto aa = alloc ? alloc->template_arguments() : spec ? spec->getTemplateArgs().asArray() : llvm::ArrayRef<TemplateArgument>{};
      if (!allocator || a.user(allocator->getLocation()) || allocator->getName() != "allocator" || !ns || ns->getName() != "std" ||
          aa.size() != 1 || aa[0].getKind() != TemplateArgument::Type || !a.ast.hasSameType(aa[0].getAsType(),args[0].getAsType()))
        return fail("container allocator");
      // Written allocator arguments are checked by sourceType, never its body.
      return argument(aa[0]);
    }
    // Extents are certified as written expressions by sourceLoc; their
    // language conversion to size_t is not an identity/width observation.
    for (unsigned i = 1; i < args.size(); ++i)
      if (args[i].getKind() == TemplateArgument::Expression) {
        if (!extentExpression(args[i].getAsExpr())) return false;
      } else if (args[i].getKind() != TemplateArgument::Integral) return fail("container extent");
    return true;
  }
  bool element(const NamedDecl* d, llvm::ArrayRef<TemplateArgument> args) {
    if (args.size() != 1 || args[0].getKind() != TemplateArgument::Type) return fail("element provenance");
    QualType input = args[0].getAsType();
    if (d->getName() == "iter_value_t") {
      const auto* spec = dyn_cast<TemplateSpecializationType>(input.getTypePtr());
      const auto* td = spec ? spec->getTemplateName().getAsTemplateDecl() : nullptr;
      if (!td || a.user(td->getLocation()) || td->getQualifiedNameAsString() != "std::ranges::iterator_t" || spec->template_arguments().size() != 1 ||
          spec->template_arguments()[0].getKind() != TemplateArgument::Type) return fail("element iterator provenance");
      input = spec->template_arguments()[0].getAsType();
    }
    return elementInput(input);
  }
  bool elementInput(QualType input) {
    if (input.isNull()) return fail("element provenance unavailable");
    const bool saved = opaque; opaque = true;
    const bool ok = type(input); opaque = saved;
    if (!ok) return false;
    if (input->isDependentType()) return true;
    const auto* record = input->getAsCXXRecordDecl();
    const auto* spec = dyn_cast_or_null<ClassTemplateSpecializationDecl>(record);
    const auto* row = spec ? registry(spec->getSpecializedTemplate()) : nullptr;
    return (row && row->classifier == "container") || fail("element requires registered container");
  }
  bool trait(const NamedDecl* d, llvm::ArrayRef<TemplateArgument> args) {
    const auto* row = registry(d);
    if (!row) return fail("library trait " + d->getNameAsString());
    if (row->classifier == "container") return container(d,args);
    if (row->classifier == "element") return element(d,args);
    const bool saved = category;
    category = row->classifier == "category";
    const bool savedOpaque = opaque; opaque = false;
    bool ok = true;
    for (const auto& arg : args) if (!argument(arg)) { ok = false; break; }
    if (ok && row->classifier == "base") for (const auto& arg : args)
      if (arg.getKind() == TemplateArgument::Type) if (auto* record = arg.getAsType()->getAsCXXRecordDecl())
        if (!bases(record)) { ok = false; break; }
    category = saved; opaque = savedOpaque; return ok;
  }
  bool bases(const CXXRecordDecl* record) {
    Budget budget(*this); if (!budget) return false;
    if (!a.user(record->getLocation())) return fail("library base");
    return proof(record->getCanonicalDecl(),5,[&] {
      if (record->hasDefinition()) for (const auto& base : record->getDefinition()->bases()) {
        if (!sourceType(base.getTypeSourceInfo())) return false;
        if (auto* parent = base.getType()->getAsCXXRecordDecl(); parent && !bases(parent)) return false;
      }
      return true;
    });
  }
  bool sourceQualifier(NestedNameSpecifierLoc loc) {
    auto t = loc.getAsTypeLoc();
    if (t.isNull()) return true;
    if (!sourceLoc(t)) return false;
    if (const auto* r = t.getType()->getAsCXXRecordDecl(); r && a.user(r->getLocation())) return bases(r);
    return true;
  }
  bool memberSelection(const DeclContext* context) {
    Budget budget(*this); if (!budget) return false;
    for (; context; context = context->getParent()) {
      const auto* record = dyn_cast<CXXRecordDecl>(context);
      if (!record) continue;
      const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(record);
      if (!spec) continue;
      const auto* definition = dyn_cast_or_null<ClassTemplateSpecializationDecl>(spec->getDefinition());
      if (!definition || !definition->getInstantiatedFrom().dyn_cast<ClassTemplateDecl*>())
        return fail("member specialization selection");
      for (const auto* primary = spec->getSpecializedTemplate(); primary;
           primary = primary->getInstantiatedFromMemberTemplate()) {
        if (a.specializedClasses.contains(primary->getCanonicalDecl()) || primary->isMemberSpecialization())
          return fail("member specialization selection");
        // Member templates also depend on the enclosing definition, including
        // the source template before it was instantiated into this class.
        if (!memberSelection(primary->getDeclContext())) return false;
      }
    }
    return true;
  }
  bool limitSpelling(const Expr* e) {
    e = e->IgnoreParenImpCasts();
    NestedNameSpecifier qualifier;
    if (const auto* d = dyn_cast<DeclRefExpr>(e)) qualifier = d->getQualifier();
    else if (const auto* m = dyn_cast<MemberExpr>(e)) qualifier = m->getQualifier();
    if (!qualifier || !qualifier.getAsType()) return fail("numeric_limits provenance");
    const auto* spec = dyn_cast<TemplateSpecializationType>(qualifier.getAsType());
    if (!spec) return fail("numeric_limits provenance");
    for (const auto& arg : spec->template_arguments()) if (!argument(arg)) return false;
    return true;
  }
  bool integerLimit(const NamedDecl* decl) {
    if (!decl || a.user(decl->getLocation())) return false;
    const auto* owner = dyn_cast<ClassTemplateSpecializationDecl>(decl->getDeclContext());
    if (!owner || owner->getName() != "numeric_limits") return false;
    const auto* ns = dyn_cast<NamespaceDecl>(owner->getDeclContext());
    if (!ns || ns->getName() != "std") return false;
    const auto* row = embeddedPortableTraits().find(a.model.dialect,"numeric_limits::" + decl->getNameAsString(),a.model.discardedArmsTargetEqual);
    if (!row) return fail("numeric_limits");
    const auto args = owner->getTemplateArgs().asArray();
    if (args.size() != 1 || args[0].getKind() != TemplateArgument::Type || !integer(args[0].getAsType())) return fail("numeric_limits type");
    return type(args[0].getAsType());
  }
  bool dependentLimit(const DependentScopeDeclRefExpr* e) {
    const auto qualifier = e->getQualifier();
    if (!qualifier || !qualifier.getAsType()) return false;
    const auto* spec = dyn_cast<TemplateSpecializationType>(qualifier.getAsType());
    const auto* td = spec ? spec->getTemplateName().getAsTemplateDecl() : nullptr;
    if (!td || td->getName() != "numeric_limits" || a.user(td->getLocation())) return false;
    const auto* context = td->getDeclContext();
    while (const auto* ns = dyn_cast<NamespaceDecl>(context)) {
      if (ns->getName() == "std") break;
      if (!ns->isInline()) return false;
      context = ns->getParent();
    }
    const auto* ns = dyn_cast<NamespaceDecl>(context);
    if (!ns || ns->getName() != "std") return false;
    if (!embeddedPortableTraits().find(a.model.dialect,"numeric_limits::" + e->getDeclName().getAsString(),a.model.discardedArmsTargetEqual)) return fail("numeric_limits");
    const auto args = spec->template_arguments();
    if (args.size() != 1 || args[0].getKind() != TemplateArgument::Type) return fail("numeric_limits type");
    return type(args[0].getAsType()) && integer(args[0].getAsType());
  }
  bool type(QualType t) {
    Budget budget(*this); if (!budget) return false;
    if (t.isNull()) return fail("type");
    const Type* raw = t.getTypePtr();
    if (const auto found = substitutions.find(raw); found != substitutions.end()) {
      // The enclosing alias proof checks this node's original TypeLoc. Use
      // its instantiated type only to resolve dependent names, never as a
      // substitute for checking the written expressions.
      const auto replacement = found->second;
      substitutions.erase(found);
      const bool ok = type(replacement);
      substitutions.emplace(raw,replacement);
      return ok;
    }
    if (const auto* p = dyn_cast<TemplateTypeParmType>(raw)) {
      if (!p->getDecl()) return fail("type provenance unavailable");
      parameters.insert(p->getDecl());
      categoryOnly &= category; return true;
    }
    if (const auto* predefined = dyn_cast<PredefinedSugarType>(raw))
      return (a.model.discardedArmsTargetEqual && type(predefined->desugar())) || fail("integer width");
    if (const auto* dep = dyn_cast<DependentNameType>(raw)) {
      if (dep->getIdentifier() && dep->getIdentifier()->getName() == "value_type" && dep->getQualifier().getAsType()) {
        return elementInput(QualType(dep->getQualifier().getAsType(),0));
      }
      return fail("dependent member type");
    }
    if (const auto* usingType = dyn_cast<UsingType>(raw)) {
      const auto* decl = usingType->getDecl()->getIntroducer();
      if (a.macro(decl->getSourceRange())) return fail("macro");
      if (auto r = a.range(decl->getSourceRange()); r && a.crosses(*r)) return fail("macro");
      return type(usingType->desugar());
    }
    if (const auto* alias = dyn_cast<TypedefType>(raw)) {
      const auto* decl = alias->getDecl();
      if (!a.user(decl->getLocation())) {
        const auto name = decl->getNameAsString();
        if (name == "value_type") {
          const auto* owner = dyn_cast<ClassTemplateSpecializationDecl>(decl->getDeclContext());
          const auto* row = owner ? registry(owner->getSpecializedTemplate()) : nullptr;
          if (row && row->classifier == "container") {
            const bool saved = opaque; opaque = true;
            const bool ok = container(owner->getSpecializedTemplate(),owner->getTemplateArgs().asArray());
            opaque = saved; return ok;
          }
        }
        if (a.model.discardedArmsTargetEqual && (name == "size_t" || name == "ptrdiff_t" || name == "intmax_t" ||
              name == "int64_t" || name == "uint64_t" || name == "int32_t")) {
          const auto* b = decl->getUnderlyingType()->getAs<BuiltinType>();
          return b && integer(decl->getUnderlyingType().getCanonicalType());
        }
        if (category && (name == "int8_t" || name == "uint8_t" || name == "int16_t" || name == "uint16_t" ||
                         name == "int32_t" || name == "uint32_t" || name == "int64_t" || name == "uint64_t"))
          return type(decl->getUnderlyingType().getCanonicalType());
        return fail("library typedef " + name);
      }
      return proof(decl,0,[&] { return memberSelection(decl->getDeclContext()) && sourceType(decl->getTypeSourceInfo()); });
    }
    if (const auto* spec = dyn_cast<TemplateSpecializationType>(raw)) {
      templateName(spec->getTemplateName());
      auto* td = spec->getTemplateName().getAsTemplateDecl();
      if (!td) return fail("dependent type");
      if (!a.user(td->getLocation())) return trait(td,spec->template_arguments());
      const auto* alias = dyn_cast<TypeAliasTemplateDecl>(td);
      const bool savedOpaque = opaque;
      if (alias && projectsElement(alias->getTemplatedDecl()->getUnderlyingType())) opaque = true;
      bool argumentsOK = true;
      for (const auto& arg : spec->template_arguments()) if (!argument(arg)) { argumentsOK = false; break; }
      opaque = savedOpaque;
      if (!argumentsOK) return false;
      if (alias) {
        if (!spec->isTypeAlias()) return fail("alias expansion unavailable");
        if (!memberSelection(alias->getDeclContext())) return false;
        const auto* savedContext = aliasContext;
        auto savedSubstitutions = substitutions;
        aliasContext = spec;
        const bool bound = bindTypes(alias->getTemplatedDecl()->getUnderlyingType(),spec->getAliasedType());
        const bool ok = bound && proof(alias,0,[&] { return sourceType(alias->getTemplatedDecl()->getTypeSourceInfo()); });
        substitutions = std::move(savedSubstitutions); aliasContext = savedContext;
        return ok;
      }
      return true;
    }
    if (const auto* p = dyn_cast<SubstTemplateTypeParmType>(raw)) {
      parameters.insert(p->getReplacedParameter()); categoryOnly &= category;
      return type(p->getReplacementType());
    }
    if (const auto* p = dyn_cast<ParenType>(raw)) return type(p->getInnerType());
    if (const auto* p = dyn_cast<PackExpansionType>(raw)) return type(p->getPattern());
    if (const auto* b = dyn_cast<BuiltinType>(raw)) {
      if (arithmetic) return b->getKind() == BuiltinType::Dependent || resolvedInteger(t);
      if (sizeOperand && a.model.discardedArmsTargetEqual &&
          (b->getKind() == BuiltinType::LongDouble || b->getKind() == BuiltinType::Char_S ||
           b->getKind() == BuiltinType::Char_U || b->getKind() == BuiltinType::WChar_S || b->getKind() == BuiltinType::WChar_U)) return true;
      switch (b->getKind()) {
      case BuiltinType::Void: case BuiltinType::NullPtr: case BuiltinType::Bool:
      case BuiltinType::Char8: case BuiltinType::Char16: case BuiltinType::Char32:
      case BuiltinType::Float: case BuiltinType::Double: return true;
      case BuiltinType::Int: case BuiltinType::UInt: case BuiltinType::Short: case BuiltinType::UShort:
      case BuiltinType::Long: case BuiltinType::ULong: case BuiltinType::LongLong: case BuiltinType::ULongLong:
      case BuiltinType::SChar: case BuiltinType::UChar:
        return category || a.model.discardedArmsTargetEqual || fail("builtin integer identity");
      default: return fail("extended or character type");
      }
    }
    if (const auto* r = dyn_cast<ReferenceType>(raw)) return type(r->getPointeeType());
    if (const auto* p = dyn_cast<PointerType>(raw)) return type(p->getPointeeType());
    if (const auto* arr = dyn_cast<ArrayType>(raw)) {
      if (!type(arr->getElementType())) return false;
      if (auto* dependent = dyn_cast<DependentSizedArrayType>(arr)) return expr(dependent->getSizeExpr());
      return true;
    }
    if (const auto* f = dyn_cast<FunctionProtoType>(raw)) {
      if (!type(f->getReturnType())) return false;
      if (f->getNoexceptExpr() && !expr(f->getNoexceptExpr())) return false;
      for (auto t : f->param_types()) if (!type(t)) return false;
      return true;
    }
    if (const auto* e = dyn_cast<EnumType>(raw)) {
      if (!a.user(e->getDecl()->getLocation())) return fail("library enum");
      enclosingParameters(e->getDecl());
      return true;
    }
    if (const auto* r = dyn_cast<RecordType>(raw)) {
      if (!a.user(r->getDecl()->getLocation())) {
        if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r->getDecl()))
          if (const auto* row = registry(spec->getSpecializedTemplate()); row && row->classifier == "container")
            return container(spec->getSpecializedTemplate(),spec->getTemplateArgs().asArray());
        return fail("library type");
      }
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r->getDecl()))
        for (const auto& arg : spec->getTemplateArgs().asArray()) if (!argument(arg)) return false;
      enclosingParameters(r->getDecl());
      return true;
    }
    return fail(std::string("type provenance ") + raw->getTypeClassName());
  }
  bool function(const FunctionDecl* f, const CallExpr* call) {
    if (isa<CXXOperatorCallExpr>(call)) return fail("operator call");
    if (call->usesADL()) for (const auto* arg : call->arguments())
      if (!arg->getType()->isBuiltinType() || !arg->getType()->isIntegerType()) return fail("ADL call");
    if (f && integerLimit(f)) return limitSpelling(call->getCallee()) && (call->getNumArgs() == 0 || fail("numeric_limits arguments"));
    if (!f || !a.user(f->getLocation()) || !f->isConstexpr() || !f->hasBody() ||
        (isa<CXXMethodDecl>(f) && !cast<CXXMethodDecl>(f)->isStatic()) || f->getTrailingRequiresClause()) return fail("call");
    const FunctionDecl* body = f->getDefinition();
    if (!body) return fail("call definition");
    const FunctionTemplateDecl* primary = f->getPrimaryTemplate();
    if (!primary) primary = f->getDescribedFunctionTemplate();
    const NamedDecl* named = primary ? static_cast<const NamedDecl*>(primary) : f;
    unsigned count = 0;
    for (const auto* d : named->getDeclContext()->lookup(named->getDeclName())) if (d->getCanonicalDecl() == named->getCanonicalDecl()) ++count; else return fail("overloaded or using call");
    if (count != 1 || (primary && primary->hasAssociatedConstraints())) return fail("constrained call");
    for (auto* p : f->parameters()) if (p->hasDefaultArg() || !sourceInteger(p->getTypeSourceInfo())) return fail("call parameter");
    const bool savedArithmetic = arithmetic; arithmetic = true;
    const bool signature = sourceType(f->getTypeSourceInfo()); arithmetic = savedArithmetic;
    if (!signature || !integer(f->getReturnType())) {
      // Function TypeLoc contains the return type and every parameter type.
      return false;
    }
    if (primary) {
      for (auto* p : *primary->getTemplateParameters()) {
        if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) return fail("default template argument");
        if (const auto* t = dyn_cast<NonTypeTemplateParmDecl>(p); t && t->hasDefaultArgument()) return fail("default template argument");
      }
    }
    const Expr* callee = call->getCallee()->IgnoreParenImpCasts();
    if (const auto* ref = dyn_cast<DeclRefExpr>(callee)) {
      if (!sourceQualifier(ref->getQualifierLoc())) return false;
      if (isa<UsingShadowDecl>(ref->getFoundDecl())) return fail("using call");
      for (const auto& arg : ref->template_arguments()) if (!written(arg)) return false;
    } else if (const auto* ref = dyn_cast<MemberExpr>(callee)) {
      // A static function can also be called through an evaluated object
      // expression. That extra expression is outside the integer call grammar.
      if (!ref->isImplicitAccess()) return fail("call object");
      if (!sourceQualifier(ref->getQualifierLoc())) return false;
      for (const auto& arg : ref->template_arguments()) if (!written(arg)) return false;
    } else if (const auto* ref = dyn_cast<UnresolvedLookupExpr>(callee)) {
      if (ref->getNumDecls() != 1) return fail("unresolved call");
      for (const auto& arg : ref->template_arguments()) if (!written(arg)) return false;
    } else return fail("call provenance");
    for (auto* arg : call->arguments()) if (!expr(arg)) return false;
    if (const auto* args = f->getTemplateSpecializationArgs()) for (const auto& arg : args->asArray()) if (!argument(arg)) return false;
    return proof(body,1,[&] {
      const auto savedLocals = locals; const bool savedPure = pure;
      pure = true;
      for (auto* p : body->parameters()) locals.insert(p);
      bool ok = stmt(body->getBody());
      locals = savedLocals; pure = savedPure; return ok;
    });
  }
  bool expr(const Expr* e) {
    Budget budget(*this); if (!budget) return false;
    if (!e) return fail("expression");
    if (a.macro(e->getSourceRange())) return fail("macro");
    if (auto r = a.range(e->getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (const auto* subst = dyn_cast<SubstNonTypeTemplateParmExpr>(e)) {
      parameters.insert(subst->getParameter());
      // Clang synthesizes an enum-typed IntegerLiteral for a substituted enum
      // argument. Its written value is certified at the instantiation sites.
      const bool saved = arithmetic; arithmetic = true;
      const bool certified = sourceType(subst->getParameter()->getTypeSourceInfo()); arithmetic = saved;
      if (!certified) return false;
      if (subst->getParameter()->getType()->isEnumeralType()) return true;
      return expr(subst->getReplacement());
    }
    if (const auto* c = dyn_cast<ConstantExpr>(e)) return expr(c->getSubExpr());
    if (const auto* p = dyn_cast<ParenExpr>(e)) return expr(p->getSubExpr());
    if (const auto* list = dyn_cast<InitListExpr>(e)) {
      if (!integer(e->getType())) return false;
      if (list->getNumInits() != 1) return fail("integer initialization");
      return expr(list->getInit(0));
    }
    if (const auto* c = dyn_cast<CastExpr>(e)) {
      const auto kind = c->getCastKind();
      if (kind == CK_PointerToBoolean && c->getSubExpr()->getType()->isNullPtrType()) return expr(c->getSubExpr());
      if (kind != CK_NoOp && kind != CK_LValueToRValue && kind != CK_IntegralCast && kind != CK_IntegralToBoolean) return fail("conversion");
      if (const auto* explicitCast = dyn_cast<ExplicitCastExpr>(c))
        if (!sourceInteger(explicitCast->getTypeInfoAsWritten())) return false;
      return integer(c->getType()) && expr(c->getSubExpr());
    }
    if (isa<CXXBoolLiteralExpr,CXXNullPtrLiteralExpr>(e)) return true;
    if (isa<IntegerLiteral>(e)) return integer(e->getType());
    if (const auto* pack = dyn_cast<SizeOfPackExpr>(e)) { parameters.insert(pack->getPack()); return true; }
    if (const auto* u = dyn_cast<UnaryExprOrTypeTraitExpr>(e)) {
      if (u->getKind() != UETT_SizeOf) return fail("alignof");
      if (!a.model.discardedArmsTargetEqual) return fail("sizeof");
      QualType t = u->getTypeOfArgument();
      if (const auto* usingType = dyn_cast<UsingType>(t.getTypePtr())) t = usingType->desugar();
      const bool saved = sizeOperand; sizeOperand = true;
      const bool certified = u->isArgumentType() ? sourceType(u->getArgumentTypeInfo()) : expr(u->getArgumentExpr());
      sizeOperand = saved;
      if (!certified) return false;
      if (t->isDependentType()) return true;
      const auto* b = t->getAs<BuiltinType>();
      if (!b || b->getKind() == BuiltinType::Bool || b->getKind() == BuiltinType::Int128 || b->getKind() == BuiltinType::UInt128) return fail("sizeof");
      return b->getKind() == BuiltinType::Float || b->getKind() == BuiltinType::Double || b->getKind() == BuiltinType::LongDouble ||
             b->getKind() == BuiltinType::Char_S || b->getKind() == BuiltinType::Char_U ||
             b->getKind() == BuiltinType::WChar_S || b->getKind() == BuiltinType::WChar_U || integer(t);
    }
    if (const auto* b = dyn_cast<BinaryOperator>(e)) {
      // sizeof... is portable even though its language-supplied result type is
      // size_t. Comparing a count with a small nonnegative literal needs no
      // assumption about size_t's width. Arithmetic still requires stable widths.
      if (b->isComparisonOp()) {
        const auto* left = b->getLHS()->IgnoreParenImpCasts();
        const auto* right = b->getRHS()->IgnoreParenImpCasts();
        auto countOrSmall = [](const Expr* x) {
          const auto* n = dyn_cast<IntegerLiteral>(x);
          return isa<SizeOfPackExpr>(x) || (n && n->getValue().ule(32767));
        };
        if ((isa<SizeOfPackExpr>(left) || isa<SizeOfPackExpr>(right)) && countOrSmall(left) && countOrSmall(right))
          return expr(left) && expr(right);
      }
      if (!pure && b->isAssignmentOp()) return fail("assignment");
      return expr(b->getLHS()) && expr(b->getRHS()) && integer(b->getLHS()->getType()) && integer(b->getRHS()->getType());
    }
    if (const auto* u = dyn_cast<UnaryOperator>(e)) {
      if (u->isIncrementDecrementOp() && !pure) return fail("increment");
      if (u->getOpcode() == UO_AddrOf || u->getOpcode() == UO_Deref) return fail("pointer operator");
      return integer(u->getType()) && expr(u->getSubExpr());
    }
    if (const auto* c = dyn_cast<ConditionalOperator>(e)) return expr(c->getCond()) && expr(c->getTrueExpr()) && expr(c->getFalseExpr());
    if (const auto* d = dyn_cast<DeclRefExpr>(e)) {
      const auto* decl = d->getDecl();
      if (deferredMembers.contains(d->getLocation().getRawEncoding())) {
        const auto* member = dyn_cast<VarDecl>(decl);
        if (!member) return fail("deferred member is not a user static constexpr data member");
        if (!a.user(member->getLocation()) || !member->isStaticDataMember() || !member->isConstexpr())
          return fail("variable");
        if (!memberSelection(member->getDeclContext())) return false;
      }
      if (const auto expected = deferredPatterns.find(d->getLocation().getRawEncoding()); expected != deferredPatterns.end()) {
        const auto* member = dyn_cast<VarDecl>(decl);
        const auto* from = member ? memberPattern(member) : nullptr;
        if (!from || from->getCanonicalDecl() != expected->second) return fail("deferred member is not a user static constexpr data member");
      }
      if (integerLimit(decl)) return limitSpelling(d);
      // Per-member argument rule: S::M certifies S only at dep(M).
      std::optional<std::set<unsigned>> restricted;
      if (const auto* member = dyn_cast<VarDecl>(decl); member && member->isStaticDataMember() &&
          isa<ClassTemplateSpecializationDecl>(member->getDeclContext()) && d->getQualifier() && d->getQualifier().getAsType() &&
          a.ast.hasSameType(QualType(d->getQualifier().getAsType(),0),a.ast.getCanonicalTagType(cast<CXXRecordDecl>(member->getDeclContext()))))
        if (const auto positions = memberPositions(member))
          if (const auto certified = memberQualifier(d->getQualifierLoc(),memberPattern(member),*positions)) {
            if (!*certified) return false;
            restricted = positions;
          }
      if (restricted) {
        const auto* v = cast<VarDecl>(decl);
        if (!a.user(v->getLocation()) || !v->isConstexpr() || !v->getInit()) return fail("variable");
        if (!memberSelection(v->getDeclContext())) return false;
        const auto* owner = cast<ClassTemplateSpecializationDecl>(v->getDeclContext());
        if (!capture([&] { return provenanceAt(owner,*restricted); })) return fail("member argument provenance");
        // The member's own dependence is accounted by the qualifier; it
        // must stay within dep(M).
        const auto recorded = capture([&] {
          return proof(v,7,[&] {
            if (v->getTypeSourceInfo() && v->getTypeSourceInfo()->getType()->getContainedAutoType()) return sourceAuto(v) && expr(v->getInit());
            return sourceInteger(v->getTypeSourceInfo()) && expr(v->getInit());
          });
        });
        if (!recorded) return false;
        for (const auto* p : *recorded) if (const auto i = positionIn(owner,p); !i || !restricted->contains(*i)) return fail("member dependence");
        return true;
      }
      if (!sourceQualifier(d->getQualifierLoc())) return false;
      if (decl->getName() == "value") {
        if (const auto qualifier = d->getQualifier(); qualifier && qualifier.getAsType()) {
          const auto* spec = dyn_cast<TemplateSpecializationType>(qualifier.getAsType());
          if (spec && registry(spec->getTemplateName().getAsTemplateDecl())) return type(QualType(spec,0));
        }
      }
      if (locals.contains(decl)) return true;
      if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(decl)) {
        parameters.insert(decl);
        const bool saved = arithmetic; arithmetic = true;
        const bool ok = sourceType(n->getTypeSourceInfo()); arithmetic = saved; return ok;
      }
      if (const auto* item = dyn_cast<EnumConstantDecl>(decl)) {
        if (!a.user(item->getLocation())) return fail("library enumerator");
        const auto* owner = cast<EnumDecl>(item->getDeclContext());
        enclosingParameters(owner);
        for (auto* earlier : owner->enumerators()) {
          if (earlier->getInitExpr() && !expr(earlier->getInitExpr())) return false;
          if (earlier == item) break;
        }
        return true;
      }
      if (const auto* v = dyn_cast<VarTemplateSpecializationDecl>(decl)) {
        if (!a.user(v->getLocation()))
          return traitSpelling(v->getSpecializedTemplate(),d->template_arguments()) && trait(v->getSpecializedTemplate(),v->getTemplateArgs().asArray());
        for (const auto& arg : d->template_arguments()) if (!written(arg)) return false;
        if (!defaults(v->getSpecializedTemplate(),d->getNumTemplateArgs())) return false;
      }
      if (const auto* v = dyn_cast<VarDecl>(decl)) {
        if (!a.user(v->getLocation()) || !v->isConstexpr() || !v->getInit()) return fail("variable");
        return proof(v,2,[&] {
          if (v->isStaticDataMember() && d->getQualifier() && d->getQualifier().getAsType()) {
            if (!memberSelection(v->getDeclContext())) return false;
            if (const auto* owner = dyn_cast<ClassTemplateSpecializationDecl>(v->getDeclContext())) {
              if (!a.user(owner->getSpecializedTemplate()->getLocation()) || !provenance(owner)) return fail("member argument provenance");
            }
          }
          if ((v->getTypeSourceInfo() && v->getTypeSourceInfo()->getType()->getContainedAutoType()))
            return sourceAuto(v) && expr(v->getInit());
          return sourceInteger(v->getTypeSourceInfo()) && expr(v->getInit());
        });
      }
      return fail("reference");
    }
    if (const auto* conceptExpr = dyn_cast<ConceptSpecializationExpr>(e)) {
      const auto* decl = conceptExpr->getNamedConcept();
      const auto* spelling = conceptExpr->getTemplateArgsAsWritten();
      if (!a.user(decl->getLocation()))
        return (!spelling || traitSpelling(decl,spelling->arguments())) && trait(decl,conceptExpr->getTemplateArguments());
      if (spelling) for (const auto& arg : spelling->arguments()) if (!written(arg)) return false;
      if (!defaults(decl,spelling ? spelling->getNumTemplateArgs() : 0)) return false;
      for (const auto& arg : conceptExpr->getTemplateArguments()) if (!argument(arg)) return false;
      return proof(decl,3,[&] { return expr(decl->getConstraintExpr()); });
    }
    if (const auto* call = dyn_cast<CallExpr>(e)) {
      auto* f = call->getDirectCallee();
      if (!f) if (const auto* lookup = dyn_cast<UnresolvedLookupExpr>(call->getCallee()->IgnoreParenImpCasts()); lookup && lookup->getNumDecls() == 1)
        if (const auto* t = dyn_cast<FunctionTemplateDecl>(*lookup->decls_begin())) f = t->getTemplatedDecl();
      if (!f) if (const auto* dep = dyn_cast<DependentScopeDeclRefExpr>(call->getCallee()->IgnoreParenImpCasts())) {
        if (dependentLimit(dep)) return call->getNumArgs() == 0 || fail("numeric_limits arguments");
        const auto qualifier = dep->getQualifier();
        if (!qualifier || !qualifier.getAsType() || !type(QualType(qualifier.getAsType(),0))) return fail("dependent call");
        for (auto* arg : call->arguments()) if (!expr(arg)) return false;
        return true; // Every valued condition is checked again with its resolved callee.
      }
      return function(f,call);
    }
    if (const auto* lookup = dyn_cast<UnresolvedLookupExpr>(e)) {
      if (lookup->getNumDecls() != 1 || !lookup->hasExplicitTemplateArgs()) return fail("unresolved lookup");
      auto* decl = *lookup->decls_begin();
      const auto* row = registry(decl);
      if (!row) return fail("library trait " + decl->getNameAsString());
      const bool saved = category; category = row->classifier == "category";
      bool ok = true;
      for (const auto& arg : lookup->template_arguments()) if (!written(arg)) { ok = false; break; }
      category = saved; return ok;
    }
    if (const auto* dep = dyn_cast<DependentScopeDeclRefExpr>(e)) {
      if (dependentLimit(dep)) return true;
      if (dep->getDeclName().getAsString() == "value") {
        if (const auto qualifier = dep->getQualifier(); qualifier && qualifier.getAsType()) {
          const auto* spec = dyn_cast<TemplateSpecializationType>(qualifier.getAsType());
          if (spec && registry(spec->getTemplateName().getAsTemplateDecl())) return type(QualType(spec,0));
        }
      }
      const auto qualifier = dep->getQualifier();
      if (deferMembers && !dep->hasExplicitTemplateArgs() && qualifier && qualifier.getAsType() &&
          qualifier.getAsType()->isDependentType()) {
        deferredMembers.insert(dep->getLocation().getRawEncoding());
        if (const auto* member = deferredTarget(dep)) if (const auto positions = memberPositions(member))
          if (const auto certified = memberQualifier(dep->getQualifierLoc(),member,*positions)) {
            if (*certified) deferredPatterns[dep->getLocation().getRawEncoding()] = member->getCanonicalDecl();
            return *certified;
          }
        return sourceQualifier(dep->getQualifierLoc());
      }
      return fail("dependent member access");
    }
    return fail(isa<RequiresExpr>(e) ? "requires-expression" : isa<LambdaExpr>(e) ? "lambda" : std::string("expression ") + e->getStmtClassName());
  }
  bool stmt(const Stmt* s) {
    Budget budget(*this); if (!budget) return false;
    if (!s) return true;
    if (const auto* e = dyn_cast<Expr>(s)) return expr(e);
    if (const auto* decls = dyn_cast<DeclStmt>(s)) {
      for (const auto* decl : decls->decls()) {
        const auto* v = dyn_cast<VarDecl>(decl);
        if (!v || v->isStaticLocal() || v->getTLSKind() != VarDecl::TLS_None) return fail("constexpr local");
        if (v->getType()->isReferenceType()) {
          const auto* ref = v->getInit() ? dyn_cast<DeclRefExpr>(v->getInit()->IgnoreParenImpCasts()) : nullptr;
          if (!ref || !locals.contains(ref->getDecl()) || !sourceInteger(v->getTypeSourceInfo())) return fail("nonlocal reference");
        } else if (!sourceInteger(v->getTypeSourceInfo())) return false;
        if (v->getInit() && !expr(v->getInit())) return false;
        locals.insert(v);
      }
      return true;
    }
    if (!isa<CompoundStmt,ReturnStmt,IfStmt,ForStmt,WhileStmt,DoStmt,SwitchStmt,CaseStmt,DefaultStmt,BreakStmt,ContinueStmt,NullStmt>(s)) return fail("constexpr statement");
    for (const auto* child : s->children()) if (!stmt(child)) return false;
    return true;
  }
  bool sourceAuto(const VarDecl* v) {
    const auto* info = v->getTypeSourceInfo();
    if (!info || !v->getInit()) return fail("deduction provenance unavailable");
    for (auto l = info->getTypeLoc(); !l.isNull(); l = l.getNextTypeLoc()) {
      if (a.macro(l.getSourceRange())) return fail("macro");
      if (auto r = a.range(l.getSourceRange()); r && a.crosses(*r)) return fail("macro");
    }
    return proof(v,4,[&] { return deduction(v->getInit()); });
  }
  bool deduction(const Expr* e) {
    Budget budget(*this); if (!budget) return false;
    if (!e) return fail("deduction provenance unavailable");
    if (a.macro(e->getSourceRange())) return fail("macro");
    if (auto r = a.range(e->getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (const auto* p = dyn_cast<ParenExpr>(e)) return deduction(p->getSubExpr());
    if (const auto* c = dyn_cast<ImplicitCastExpr>(e)) return deduction(c->getSubExpr());
    if (const auto* c = dyn_cast<ExprWithCleanups>(e)) return deduction(c->getSubExpr());
    if (const auto* c = dyn_cast<MaterializeTemporaryExpr>(e)) return deduction(c->getSubExpr());
    if (const auto* c = dyn_cast<CXXBindTemporaryExpr>(e)) return deduction(c->getSubExpr());
    if (const auto* b = dyn_cast<BinaryOperator>(e); b && b->getOpcode() == BO_Comma)
      return expr(b->getLHS()) && deduction(b->getRHS());
    if (const auto* r = dyn_cast<DeclRefExpr>(e)) {
      const auto* v = dyn_cast<VarDecl>(r->getDecl());
      if (v && !placeholderLoc(v->getTypeSourceInfo()).isNull()) return sourceQualifier(r->getQualifierLoc()) && ctadNode(v);
      return v && sourceQualifier(r->getQualifierLoc()) &&
        ((v->getTypeSourceInfo() && v->getTypeSourceInfo()->getType()->getContainedAutoType()) ? sourceAuto(v) : sourceType(v->getTypeSourceInfo()));
    }
    // A closure type is a unique class whose identity and category the
    // language fixes ([expr.prim.lambda.closure]/1). Only the type is a
    // source: captured values never gain provenance.
    if (const auto* lambda = dyn_cast<LambdaExpr>(e)) return closure(lambda);
    if (isa<CXXFunctionalCastExpr,CXXTemporaryObjectExpr>(e) && a.ctadNodes.contains(e)) return ctadNode(e);
    if (const auto* c = dyn_cast<CXXTemporaryObjectExpr>(e)) {
      if (!sourceType(c->getTypeSourceInfo())) return false;
      for (const auto* arg : c->arguments()) if (!deduction(arg)) return false;
      return true;
    }
    if (const auto* c = dyn_cast<CXXConstructExpr>(e); c && c->getConstructor()->isCopyOrMoveConstructor() && c->getNumArgs() == 1)
      return deduction(c->getArg(0));
    if (const auto* c = dyn_cast<CXXFunctionalCastExpr>(e))
      return sourceType(c->getTypeInfoAsWritten()) && deduction(c->getSubExpr());
    if (const auto* list = dyn_cast<InitListExpr>(e)) {
      // Written elements only: default member initializers and value
      // initialization of omitted members are not deduction sources.
      if (const auto* syntactic = list->getSyntacticForm()) list = syntactic;
      for (const auto* item : list->inits()) if (!deduction(item)) return false;
      return true;
    }
    return expr(e);
  }
  // Part A (§4.7 D3g CTAD rule). Soundness rests on the arm and class
  // tripwires; provenance only keeps "the judge forms the same
  // specializations" (A16/A18) likely.
  bool ctadFail(const std::string& why) { return fail("argument provenance unavailable: CTAD: " + why); }
  bool closure(const LambdaExpr* e) {
    if (e->getCaptureDefault() != LCD_None) return ctadFail("capture-default lambda");
    if (a.excludedLambdas.contains(e) || !a.admittedLambdas.contains(e))
      return ctadFail("lambda in a default argument, member initializer, template head, alias template or unevaluated operand");
    return true;
  }
  bool deducedClass(const ClassTemplateSpecializationDecl* s) {
    const auto found = a.ctadSites.find(s->getCanonicalDecl());
    if (found == a.ctadSites.end() || found->second.empty()) return ctadFail("attempt unknown");
    for (const auto index : found->second) if (!ctadSite(a.ctad[index],s)) return false;
    return true;
  }
  bool ctadNode(const void* node) {
    const auto found = a.ctadNodes.find(node);
    if (found == a.ctadNodes.end()) return ctadFail("attempt unknown");
    const auto& site = a.ctad[found->second];
    const auto* s = dyn_cast_or_null<ClassTemplateSpecializationDecl>(site.deduced->getAsCXXRecordDecl());
    return s ? ctadSite(site,s) : ctadFail("deduced type");
  }
  std::set<std::tuple<const void*,bool,bool>> ctadActive;
  std::map<std::tuple<const void*,bool,bool>,std::set<const Decl*>> ctadCompleted;
  bool ctadSite(const CtadAttempt& site, const ClassTemplateSpecializationDecl* s) {
    Budget budget(*this); if (!budget) return false;
    const std::tuple<const void*,bool,bool> key{site.node,category,a.model.discardedArmsTargetEqual};
    if (const auto found = ctadCompleted.find(key); found != ctadCompleted.end()) {
      parameters.insert(found->second.begin(),found->second.end());
      return true;
    }
    if (!ctadActive.insert(key).second) return fail("certification cycle");
    const bool savedOpaque = opaque; opaque = true;
    auto outer = std::move(parameters); parameters.clear();
    const bool ok = ctadCheck(site,s);
    opaque = savedOpaque; ctadActive.erase(key);
    if (ok) ctadCompleted.emplace(key,parameters);
    parameters.insert(outer.begin(),outer.end());
    return ok;
  }
  static Arity guideArity(const CXXDeductionGuideDecl* guide, const CXXDeductionGuideDecl* written) {
    if (guide->getDeductionCandidateKind() == DeductionCandidate::Copy) return {1,1,false};
    if (guide->getDeductionCandidateKind() == DeductionCandidate::Aggregate) return {0,0,true};
    auto r = arity(written);
    if (const auto* c = written->getCorrespondingConstructor()) {
      const auto own = arity(c);
      r.min = std::min(r.min,own.min); r.max = std::max(r.max,own.max); r.unbounded |= own.unbounded;
    }
    return r;
  }
  bool ctadCheck(const CtadAttempt& site, const ClassTemplateSpecializationDecl* s) {
    if (!site.unsupported.empty()) return ctadFail(site.unsupported);
    if (a.macro(site.range)) return fail("macro");
    if (auto r = a.range(site.range); r && a.crosses(*r)) return fail("macro");
    const auto* named = site.placeholder.getTypePtr()->getTemplateName().getAsTemplateDecl();
    if (isa_and_nonnull<TypeAliasTemplateDecl>(named)) return ctadFail("alias template");
    const auto* td = dyn_cast_or_null<ClassTemplateDecl>(named);
    if (!td || td->getCanonicalDecl() != s->getSpecializedTemplate()->getCanonicalDecl()) return ctadFail("deduced template");
    if (a.ctadUnaccounted.contains(s->getCanonicalDecl()) || a.ctadUnaccounted.contains(td->getCanonicalDecl()))
      return ctadFail("unaccounted placeholder");
    if (!inheritedGate(td,site)) return false;
    // Clang does not record the selected guide. Certify every used guide
    // specialization returning S that accepts this attempt's argument count.
    unsigned candidates = 0;
    if (const auto found = a.usedGuides.find(s->getCanonicalDecl()); found != a.usedGuides.end())
      for (const auto* guide : found->second) {
        const auto* written = guide->getPrimaryTemplate() ? cast<CXXDeductionGuideDecl>(guide->getPrimaryTemplate()->getTemplatedDecl()) : guide;
        const auto range = guideArity(guide,written);
        const auto counts = site.arities();
        if (std::none_of(counts.begin(),counts.end(),[&](unsigned n) { return range.accepts(n); })) continue;
        ++candidates;
        if (!certifyGuide(guide,written,range,site,td,s)) return false;
      }
    if (!candidates) return ctadFail("selected guide unknown");
    for (const auto* enclosing : site.contexts)
      if (enclosing->getCanonicalDecl() != s->getCanonicalDecl() && !provenance(enclosing)) return false;
    return true;
  }
  // P2582 (C++23) adds guides from inherited constructors and base guides.
  // GCC >= 14 forms them in C++23, the parse's Clang does not, so a class that
  // inherits constructors is admitted only if (a) the judge forms none, (b)
  // the checking compiler forms them too, or (c) every inherited candidate is
  // arity-dead at this attempt.
  bool inheritedGate(const ClassTemplateDecl* td, const CtadAttempt& site) {
    std::vector<const CXXRecordDecl*> definitions{td->getTemplatedDecl()};
    SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
    const_cast<ClassTemplateDecl*>(td)->getPartialSpecializations(partials);
    definitions.insert(definitions.end(),partials.begin(),partials.end());
    bool inherits = false, unresolved = false;
    std::vector<const CXXRecordDecl*> bases;
    for (const auto* definition : definitions) {
      if (!(definition = definition->getDefinition())) continue;
      for (const auto* member : definition->decls()) {
        const auto* named = dyn_cast<NamedDecl>(member);
        if (!named || !isa<UsingDecl,UnresolvedUsingValueDecl,UsingPackDecl>(member) ||
            named->getDeclName().getNameKind() != DeclarationName::CXXConstructorName) continue;
        inherits = true;
        NestedNameSpecifier qualifier;
        if (const auto* u = dyn_cast<UsingDecl>(member)) qualifier = u->getQualifier();
        else if (const auto* u = dyn_cast<UnresolvedUsingValueDecl>(member)) qualifier = u->getQualifier();
        const Type* type = qualifier ? qualifier.getAsType() : nullptr;
        const CXXRecordDecl* base = nullptr;
        if (const auto* spec = type ? type->getAs<TemplateSpecializationType>() : nullptr)
          if (const auto* t = dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl())) base = t->getTemplatedDecl();
        if (!base && type) base = type->getAsCXXRecordDecl();
        if (base) bases.push_back(base); else unresolved = true;
      }
    }
    if (!inherits || a.model.inheritedCtadGate == "absent on judge" || a.model.inheritedCtadGate == "formed by checking compiler") return true;
    if (unresolved) return ctadFail("inherited-guide gate (unresolved base)");
    for (const auto* base : bases) {
      // Conservatively also the base's copy deduction candidate (1) and
      // hypothetical default-constructor guide (0); no chains.
      std::vector<Arity> candidates{{0,1,false}};
      const auto* definition = base->getDefinition();
      if (!definition || definition->isAggregate()) return ctadFail("inherited-guide gate (base definition)");
      for (const auto* member : definition->decls()) {
        if (isa<UsingDecl,UnresolvedUsingValueDecl,UsingPackDecl>(member) && cast<NamedDecl>(member)->getDeclName().getNameKind() == DeclarationName::CXXConstructorName)
          return ctadFail("inherited-guide gate (constructor chain)");
        const auto* ctor = dyn_cast<CXXConstructorDecl>(member);
        if (const auto* t = dyn_cast<FunctionTemplateDecl>(member)) ctor = dyn_cast<CXXConstructorDecl>(t->getTemplatedDecl());
        if (ctor) candidates.push_back(arity(ctor));
      }
      if (const auto* baseTemplate = base->getDescribedClassTemplate()) {
        const auto name = a.ast.DeclarationNames.getCXXDeductionGuideName(const_cast<ClassTemplateDecl*>(baseTemplate));
        for (const auto* found : baseTemplate->getDeclContext()->getRedeclContext()->lookup(name)) {
          const auto* guide = dyn_cast<CXXDeductionGuideDecl>(found);
          if (const auto* t = dyn_cast<FunctionTemplateDecl>(found)) guide = dyn_cast<CXXDeductionGuideDecl>(t->getTemplatedDecl());
          if (guide) candidates.push_back(arity(guide));
        }
      }
      for (const auto n : site.arities())
        for (const auto& candidate : candidates)
          if (candidate.accepts(n)) return ctadFail("inherited-guide gate (inherited candidate of arity " + std::to_string(n) + ")");
    }
    return true;
  }
  static bool initializerListParameter(const FunctionDecl* f) {
    for (const auto* p : f->parameters()) {
      const auto t = p->getType().getNonReferenceType();
      if (const auto* spec = t->getAs<TemplateSpecializationType>())
        if (const auto* td = spec->getTemplateName().getAsTemplateDecl(); td && td->getName() == "initializer_list") return true;
      if (const auto* r = t->getAsCXXRecordDecl(); r && r->getName() == "initializer_list") return true;
    }
    return false;
  }
  // Deduced sources per template parameter. Qualified dependent names are
  // non-deduced contexts and supply nothing; alias templates are looked
  // through; any other dependent form fails closed.
  // Keyed by (depth, index): an implicit guide of a member template may name
  // the template parameters of the pattern its constructor came from.
  using Sources = std::map<std::pair<unsigned,unsigned>,std::vector<const Expr*>>;
  static std::optional<std::pair<unsigned,unsigned>> position(const NamedDecl* p) {
    if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p)) return std::pair{t->getDepth(),t->getIndex()};
    if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p)) return std::pair{n->getDepth(),n->getIndex()};
    if (const auto* t = dyn_cast<TemplateTemplateParmDecl>(p)) return std::pair{t->getDepth(),t->getIndex()};
    return {};
  }
  bool collectSources(QualType t, const Expr* arg, Sources& out, unsigned depth) {
    if (t.isNull() || depth > 32) return ctadFail("deduction");
    const Type* raw = t.getTypePtr();
    if (const auto* p = dyn_cast<TemplateTypeParmType>(raw)) {
      if (!p->getDecl()) return ctadFail("deduction");
      out[{p->getDepth(),p->getIndex()}].push_back(arg); return true;
    }
    if (const auto* r = dyn_cast<ReferenceType>(raw)) return collectSources(r->getPointeeType(),arg,out,depth+1);
    if (const auto* p = dyn_cast<PointerType>(raw)) return collectSources(p->getPointeeType(),arg,out,depth+1);
    if (isa<DependentNameType>(raw)) return true;
    if (const auto* spec = dyn_cast<TemplateSpecializationType>(raw)) {
      if (spec->isTypeAlias()) return collectSources(spec->getAliasedType(),arg,out,depth+1);
      if (!isa_and_nonnull<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl()))
        return !t->isDependentType() || ctadFail("deduction");
      for (const auto& x : spec->template_arguments()) {
        if (x.getKind() == TemplateArgument::Type) { if (!collectSources(x.getAsType(),arg,out,depth+1)) return false; }
        else if (x.getKind() == TemplateArgument::Expression) {
          const auto* ref = dyn_cast<DeclRefExpr>(x.getAsExpr()->IgnoreParenImpCasts());
          if (const auto* n = ref ? dyn_cast<NonTypeTemplateParmDecl>(ref->getDecl()) : nullptr) out[{n->getDepth(),n->getIndex()}].push_back(arg);
          else if (x.getAsExpr()->isValueDependent()) return ctadFail("deduction");
        } else if (x.isDependent()) return ctadFail("deduction");
      }
      return true;
    }
    return !t->isDependentType() || ctadFail("deduction");
  }
  bool parameterSource(const NamedDecl* p, const Sources& sources, const TemplateArgument& value) {
    const auto at = position(p);
    if (!at) return ctadFail("template parameter");
    if (const auto found = sources.find(*at); found != sources.end()) {
      for (const auto* arg : found->second) if (!deduction(arg)) return false;
      return true;
    }
    if (p->isTemplateParameterPack()) return (value.getKind() == TemplateArgument::Pack && !value.pack_size()) || ctadFail("parameter pack");
    if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) return written(t->getDefaultArgument());
    if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) return written(n->getDefaultArgument());
    return ctadFail("undeduced parameter " + p->getNameAsString());
  }
  bool certifyGuide(const CXXDeductionGuideDecl* guide, const CXXDeductionGuideDecl* written, const Arity& range,
                    const CtadAttempt& site, const ClassTemplateDecl* td, const ClassTemplateSpecializationDecl* s) {
    switch (guide->getDeductionCandidateKind()) {
    case DeductionCandidate::Aggregate: return ctadFail("aggregate deduction");
    case DeductionCandidate::Copy:
      // The class arguments are those of the argument's own type.
      return (site.args.size() == 1 && !site.braced) ? deduction(site.args[0]) : ctadFail("copy deduction");
    default: break;
    }
    if (written->getSourceDeductionGuideKind() != CXXDeductionGuideDecl::SourceDeductionGuideKind::None) return ctadFail("alias template");
    // Braced initializers: certify only the element phase.
    if (site.braced && (initializerListParameter(written) || !range.accepts(site.args.size()))) return ctadFail("initializer-list deduction");
    Sources sources;
    if (written->isImplicit()) {
      // Implicit guide of the primary template's constructor C: the class
      // arguments are the class parameters deduced from C's written
      // parameters, or the class template's written defaults.
      const auto* c = written->getCorrespondingConstructor();
      if (c) {
        if (!a.user(c->getLocation())) return ctadFail("library constructor");
        // Positions must denote td's own parameters (no outer template level).
        const auto* owner = c->getParent()->getDescribedClassTemplate();
        if (!owner || owner->getTemplateParameters()->getDepth() != td->getTemplateParameters()->getDepth())
          return ctadFail("constructor template level");
        if (a.macro(c->getSourceRange())) return fail("macro");
        if (auto r = a.range(c->getSourceRange()); r && a.crosses(*r)) return fail("macro");
        for (unsigned i = 0; i < std::min<std::size_t>(c->getNumParams(),site.args.size()); ++i) {
          if (c->getParamDecl(i)->isParameterPack()) return ctadFail("parameter pack");
          if (!collectSources(c->getParamDecl(i)->getType(),site.args[i],sources,0)) return false;
        }
      } else if (!site.args.empty()) return ctadFail("implicit guide");
      const auto* params = td->getTemplateParameters();
      const auto args = s->getTemplateArgs().asArray();
      if (args.size() != params->size()) return ctadFail("class arguments");
      for (unsigned i = 0; i < params->size(); ++i) if (!parameterSource(params->getParam(i),sources,args[i])) return false;
      return true;
    }
    // User guide: its parameters are deduced like a function template's; the
    // written return type is certified with the deduced values substituted.
    if (!a.user(written->getLocation())) return ctadFail("library guide");
    if (a.macro(written->getSourceRange())) return fail("macro");
    if (auto r = a.range(written->getSourceRange()); r && a.crosses(*r)) return fail("macro");
    const auto loc = written->getFunctionTypeLoc();
    if (loc.isNull()) return ctadFail("guide spelling");
    const auto* primary = guide->getPrimaryTemplate();
    if (!primary) return sourceLoc(loc.getReturnLoc());
    for (unsigned i = 0; i < std::min<std::size_t>(written->getNumParams(),site.args.size()); ++i) {
      if (written->getParamDecl(i)->isParameterPack()) return ctadFail("parameter pack");
      if (!collectSources(written->getParamDecl(i)->getType(),site.args[i],sources,0)) return false;
    }
    const auto* params = primary->getTemplateParameters();
    const auto* values = guide->getTemplateSpecializationArgs();
    if (!values || values->size() != params->size()) return ctadFail("guide arguments");
    auto savedSubstitutions = substitutions;
    bool ok = true;
    for (unsigned i = 0; ok && i < params->size(); ++i) {
      ok = parameterSource(params->getParam(i),sources,values->get(i));
      if (const auto* t = dyn_cast<TemplateTypeParmDecl>(params->getParam(i)); ok && t && values->get(i).getKind() == TemplateArgument::Type)
        substitutions[a.ast.getTemplateTypeParmType(t->getDepth(),t->getIndex(),t->isParameterPack(),const_cast<TemplateTypeParmDecl*>(t)).getTypePtr()] = values->get(i).getAsType();
    }
    ok = ok && sourceLoc(loc.getReturnLoc());
    substitutions = std::move(savedSubstitutions);
    return ok;
  }
  // A class, enum or enumerator declared inside a templated entity is a
  // distinct entity per enclosing specialization (its identity, a member
  // enum's fixed underlying type and so its promotions): it depends on every
  // parameter of every enclosing template (Codex, 2026-12-05).
  void enclosingParameters(const Decl* d) {
    const auto all = [&](const TemplateParameterList* params) { if (params) for (const auto* p : *params) parameters.insert(p); };
    for (const DeclContext* c = d->getDeclContext(); c; c = c->getParent()) {
      if (const auto* s = dyn_cast<ClassTemplatePartialSpecializationDecl>(c)) all(s->getTemplateParameters());
      else if (const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(c)) all(s->getSpecializedTemplate()->getTemplateParameters());
      else if (const auto* r = dyn_cast<CXXRecordDecl>(c); r && r->getDescribedClassTemplate()) all(r->getDescribedClassTemplate()->getTemplateParameters());
      else if (const auto* f = dyn_cast<FunctionDecl>(c)) {
        if (const auto* t = f->getPrimaryTemplate()) all(t->getTemplateParameters());
        if (const auto* t = f->getDescribedFunctionTemplate()) all(t->getTemplateParameters());
      }
    }
  }
  // A template-template parameter used as a template name selects the
  // template itself: record it (Codex, 2026-12-05).
  void templateName(TemplateName name) {
    if (const auto* p = dyn_cast_or_null<TemplateTemplateParmDecl>(name.getAsTemplateDecl())) parameters.insert(p);
    if (const auto* s = name.getAsSubstTemplateTemplateParm()) parameters.insert(s->getParameter());
    if (const auto* s = name.getAsSubstTemplateTemplateParmPack()) parameters.insert(s->getParameterPack());
  }
  // ---- Per-member argument rule (§4.7, 2026-12-05) ----------------------
  // "Depends on" is per template parameter: a restrictable class template
  // specialization is certified only at the positions whose parameters the
  // condition records. Anything that cannot be attributed falls back to the
  // all-arguments check above (nullopt = not applicable).
  bool restrictableTemplate(const ClassTemplateDecl* td) const {
    if (!td || !a.user(td->getLocation()) || td->getInstantiatedFromMemberTemplate() || td->isMemberSpecialization()) return false;
    if (!td->getDeclContext()->getRedeclContext()->isFileContext()) return false;
    if (a.specializedClasses.contains(td->getCanonicalDecl()) || a.memberSpecialized.contains(td->getCanonicalDecl())) return false;
    for (const auto* p : *td->getTemplateParameters())
      if (p->isTemplateParameterPack() || isa<TemplateTemplateParmDecl>(p)) return false;
    return true;
  }
  bool restrictable(const ClassTemplateSpecializationDecl* s) const {
    if (!s || isa<ClassTemplatePartialSpecializationDecl>(s) || s->isExplicitSpecialization()) return false;
    if (!restrictableTemplate(s->getSpecializedTemplate())) return false;
    if (const auto* definition = dyn_cast_or_null<ClassTemplateSpecializationDecl>(s->getDefinition());
        definition && !definition->getInstantiatedFrom().dyn_cast<ClassTemplateDecl*>()) return false;
    return true;
  }
  // Position of template parameter p in the template of context d (a class
  // template specialization or a function template specialization), over
  // every redeclaration of that template.
  static std::optional<unsigned> positionIn(const Decl* d, const Decl* p) {
    const RedeclarableTemplateDecl* td = nullptr;
    if (const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(d)) td = s->getSpecializedTemplate();
    else if (const auto* f = dyn_cast<FunctionDecl>(d)) td = f->getPrimaryTemplate();
    if (!td || !p) return std::nullopt;
    for (const auto* r : td->redecls()) {
      const auto* params = r->getTemplateParameters();
      for (unsigned i = 0; i < params->size(); ++i) if (params->getParam(i) == p) return i;
    }
    return std::nullopt;
  }
  static const VarDecl* memberPattern(const VarDecl* m) {
    if (isa<ClassTemplateSpecializationDecl>(m->getDeclContext())) return m->getInstantiatedFromStaticDataMember();
    return m;
  }
  // dep(M): the positions of M's class template that M's declared type and
  // in-class initializer record, certified on the primary's pattern.
  std::optional<std::set<unsigned>> memberPositions(const VarDecl* m) {
    if (!m || !m->isStaticDataMember()) return std::nullopt;
    if (const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(m->getDeclContext())) {
      if (m->getTemplateSpecializationKind() == TSK_ExplicitSpecialization || !restrictable(s)) return std::nullopt;
    }
    const auto* pattern = memberPattern(m);
    if (!pattern) return std::nullopt;
    const auto* record = dyn_cast<CXXRecordDecl>(pattern->getDeclContext());
    const auto* td = record ? record->getDescribedClassTemplate() : nullptr;
    if (!td || !restrictableTemplate(td)) return std::nullopt;
    if (!a.user(pattern->getLocation()) || !pattern->isConstexpr() || !pattern->getInit()) return std::nullopt;
    for (const auto* r : pattern->redecls()) if (r->isOutOfLine()) return std::nullopt;
    const auto* key = pattern->getCanonicalDecl();
    // The guard and cache live in Analysis, shared by every nested
    // sub-classifier, and the sub-classifier continues this one's budget, so
    // mutually recursive members fall back instead of recursing (Codex
    // review of caa8fd9, P2).
    if (const auto found = a.memberDependence.find(key); found != a.memberDependence.end()) return found->second;
    if (!a.memberActive.insert(key).second) return std::nullopt;
    Budget budget(*this);
    if (!budget) { a.memberActive.erase(key); return std::nullopt; }
    Portable sub(a); sub.deferMembers = true; sub.nodes = nodes; sub.depth = depth;
    const auto* info = pattern->getTypeSourceInfo();
    bool ok = info && (info->getType()->getContainedAutoType() ? sub.sourceAuto(pattern) : sub.sourceInteger(info)) && sub.expr(pattern->getInit());
    std::optional<std::set<unsigned>> result;
    if (ok) {
      result.emplace();
      for (const auto* p : sub.parameters) {
        std::optional<unsigned> at;
        for (const auto* r : td->redecls()) {
          const auto* params = r->getTemplateParameters();
          for (unsigned i = 0; i < params->size() && !at; ++i) if (params->getParam(i) == p) at = i;
        }
        if (!at) { result.reset(); break; }
        result->insert(*at);
      }
    }
    nodes = std::max(nodes,sub.nodes);
    a.memberActive.erase(key);
    // A result computed while an enclosing member was active may be a cycle
    // fallback; cache only results computed from the outermost member.
    if (a.memberActive.empty()) a.memberDependence.emplace(key,result);
    return result;
  }
  // The template-id a qualifier spells, through user typedefs/aliases.
  struct QualifierSpelling {
    std::vector<TypedefTypeLoc> chain;
    TemplateSpecializationTypeLoc spec;
    const ClassTemplateDecl* td = nullptr;
  };
  std::optional<QualifierSpelling> qualifierSpelling(NestedNameSpecifierLoc q) const {
    if (!q) return std::nullopt;
    TypeLoc loc = q.getAsTypeLoc();
    QualifierSpelling result;
    for (unsigned guard = 0; !loc.isNull() && guard < 16; ++guard) {
      if (auto t = loc.getAs<TypedefTypeLoc>(); !t.isNull()) {
        const auto* decl = t.getDecl();
        if (!decl || !a.user(decl->getLocation()) || !decl->getTypeSourceInfo()) return std::nullopt;
        result.chain.push_back(t); loc = decl->getTypeSourceInfo()->getTypeLoc(); continue;
      }
      auto spec = loc.getAs<TemplateSpecializationTypeLoc>();
      if (spec.isNull()) return std::nullopt;
      result.td = dyn_cast_or_null<ClassTemplateDecl>(spec.getTypePtr()->getTemplateName().getAsTemplateDecl());
      if (!result.td) return std::nullopt;
      for (unsigned i = 0; i < spec.getNumArgs(); ++i) if (spec.getArgLoc(i).getArgument().isPackExpansion()) return std::nullopt;
      result.spec = spec;
      return result;
    }
    return std::nullopt;
  }
  // The member a dependent Q::name denotes in every specialization, when Q
  // spells a restrictable C<...> whose primary declares name itself.
  const VarDecl* deferredTarget(const DependentScopeDeclRefExpr* e) const {
    const auto spelling = qualifierSpelling(e->getQualifierLoc());
    if (!spelling || !restrictableTemplate(spelling->td)) return nullptr;
    const auto* record = spelling->td->getTemplatedDecl()->getDefinition();
    if (!record) return nullptr;
    const auto found = record->lookup(e->getDeclName());
    if (!found.isSingleResult()) return nullptr;
    const auto* v = dyn_cast<VarDecl>(found.front());
    return v && v->isStaticDataMember() && v->getDeclContext() == record ? v : nullptr;
  }
  // Certifies a qualifier spelling C<args> of member M only at dep(M).
  std::optional<bool> memberQualifier(NestedNameSpecifierLoc q, const VarDecl* pattern, const std::set<unsigned>& positions) {
    const auto spelling = qualifierSpelling(q);
    const auto* record = dyn_cast<CXXRecordDecl>(pattern->getDeclContext());
    const auto* td = record ? record->getDescribedClassTemplate() : nullptr;
    if (!spelling || !td || spelling->td->getCanonicalDecl() != td->getCanonicalDecl()) return std::nullopt;
    const auto* params = td->getTemplateParameters();
    // A declared default at a needed position must be closed.
    for (const auto i : positions) {
      if (i < spelling->spec.getNumArgs()) continue;
      if (i >= params->size()) return std::nullopt;
      const auto* p = params->getParam(i);
      const TemplateArgumentLoc* fallback = nullptr;
      if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) fallback = &t->getDefaultArgument();
      else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) fallback = &n->getDefaultArgument();
      if (!fallback) return std::nullopt;
      const auto recorded = capture([&] { return written(*fallback); });
      if (!recorded) return false;
      if (!recorded->empty()) return std::nullopt;
    }
    for (const auto& t : spelling->chain) {
      if (a.macro(t.getSourceRange()) || a.macro(t.getDecl()->getSourceRange())) return fail("macro");
      if (auto r = a.range(t.getDecl()->getSourceRange()); r && a.crosses(*r)) return fail("macro");
      if (t.getQualifierLoc() && !sourceQualifier(t.getQualifierLoc())) return false;
      if (!memberSelection(t.getDecl()->getDeclContext())) return false;
    }
    const auto spec = spelling->spec;
    if (a.macro(spec.getSourceRange())) return fail("macro");
    if (auto r = a.range(spec.getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (spec.getQualifierLoc() && !sourceQualifier(spec.getQualifierLoc())) return false;
    for (const auto i : positions) if (i < spec.getNumArgs() && !written(spec.getArgLoc(i))) return false;
    return true;
  }
  // N2: certify an instance's contexts at the positions attributed to them.
  bool contextsProvenance(const std::vector<const Decl*>& contexts, const std::set<const Decl*>& needed,
                          const Decl* self = nullptr, const std::set<unsigned>* selfPositions = nullptr, bool* fallback = nullptr) {
    std::map<const Decl*,std::set<unsigned>> at;
    bool attributed = true;
    for (const auto* p : needed) {
      bool found = false;
      for (const auto* d : contexts) if (const auto i = positionIn(d,p)) { at[d->getCanonicalDecl()].insert(*i); found = true; }
      if (self && !found) if (const auto i = positionIn(self,p)) { at[self->getCanonicalDecl()].insert(*i); found = true; }
      attributed &= found;
    }
    // A site inside the specialization being certified may only reuse
    // positions already being certified.
    if (attributed && self) if (const auto it = at.find(self->getCanonicalDecl()); it != at.end())
      for (const auto i : it->second) if (!selfPositions || !selfPositions->contains(i)) attributed = false;
    // Within a restricted certification of self, an unattributed record or a
    // self position outside those being certified cannot be covered here:
    // the caller must redo self with the all-arguments check (Codex review
    // of caa8fd9, P1). Never skip self while falling back.
    if (self && !attributed) {
      if (!fallback) return fail("argument provenance unavailable");
      *fallback = true;
      return true;
    }
    for (const auto* d : contexts) {
      if (self && d->getCanonicalDecl() == self->getCanonicalDecl()) continue;
      const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(d);
      if (attributed && s && restrictable(s)) {
        const auto it = at.find(d->getCanonicalDecl());
        if (it != at.end() && !provenanceAt(s,it->second)) return false;
        continue;
      }
      if (!provenance(d)) return false;
    }
    return true;
  }
  // N3: provenance of a restrictable specialization at the given positions.
  using AtKey = std::tuple<const Decl*,std::set<unsigned>,bool,bool>;
  std::set<AtKey> atActive, atCompleted;
  bool provenanceAt(const ClassTemplateSpecializationDecl* s, const std::set<unsigned>& positions) {
    Budget budget(*this); if (!budget) return false;
    if (!restrictable(s)) return provenance(s);
    if (positions.empty()) return true;
    const AtKey key{s->getCanonicalDecl(),positions,category,a.model.discardedArmsTargetEqual};
    if (atCompleted.contains(key)) return true;
    if (!atActive.insert(key).second) return fail("certification cycle");
    const auto result = provenanceAtCheck(s,positions);
    atActive.erase(key);
    const bool ok = result ? *result : provenance(s);
    if (ok) atCompleted.insert(key);
    return ok;
  }
  std::optional<bool> provenanceAtCheck(const ClassTemplateSpecializationDecl* s, const std::set<unsigned>& positions) {
    const auto* canonical = s->getCanonicalDecl();
    const auto* params = s->getSpecializedTemplate()->getTemplateParameters();
    for (const auto i : positions) if (i >= params->size()) return std::nullopt;
    const bool deduced = a.classDeductions.contains(canonical);
    if (deduced) {
      const auto found = a.ctadSites.find(canonical);
      if (found == a.ctadSites.end() || found->second.empty()) return ctadFail("attempt unknown");
      for (const auto index : found->second) {
        const auto r = ctadAt(a.ctad[index],s,positions);
        if (!r) return std::nullopt;
        if (!*r) return false;
      }
    }
    const auto found = a.sites.find(canonical);
    if (!deduced && (found == a.sites.end() || found->second.empty())) return fail("argument provenance unavailable");
    if (found == a.sites.end()) return true;
    for (const auto& site : found->second) {
      if (a.constrainedAnalysis && site.currentSpecialization) continue;
      if (deduced && std::any_of(site.contexts.begin(),site.contexts.end(),[](const Decl* x) { return isa<CXXDeductionGuideDecl>(x); })) continue;
      if (site.alias || site.deductionUnavailable) return std::nullopt;
      for (const auto& arg : site.arguments) if (arg.getArgument().isPackExpansion()) return std::nullopt;
      for (const auto i : positions) if (i >= site.arguments.size() && site.deduced.contains(i)) return std::nullopt;
      const bool savedOpaque = opaque; opaque = true;
      bool defaultsOpen = false;
      auto recorded = capture([&] {
        for (const auto i : positions) {
          if (i < site.arguments.size()) { if (!written(site.arguments[i])) return false; continue; }
          const auto* p = params->getParam(i);
          const TemplateArgumentLoc* fallback = nullptr;
          if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) fallback = &t->getDefaultArgument();
          else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) fallback = &n->getDefaultArgument();
          if (!fallback) return fail("argument provenance unavailable");
          const auto own = capture([&] { return written(*fallback); });
          if (!own) return false;
          defaultsOpen |= !own->empty();
        }
        return true;
      });
      opaque = savedOpaque;
      if (defaultsOpen) return std::nullopt;
      if (!recorded) return false;
      bool fallback = false;
      if (!contextsProvenance(site.contexts,*recorded,s,&positions,&fallback)) return false;
      if (fallback) return std::nullopt;
    }
    return true;
  }
  bool inheritsConstructors(const ClassTemplateDecl* td) const {
    const auto* definition = td->getTemplatedDecl()->getDefinition();
    if (!definition) return false;
    for (const auto* member : definition->decls())
      if (isa<UsingDecl,UnresolvedUsingValueDecl,UsingPackDecl>(member) &&
          cast<NamedDecl>(member)->getDeclName().getNameKind() == DeclarationName::CXXConstructorName) return true;
    return false;
  }
  struct Mentions : RecursiveASTVisitor<Mentions> {
    unsigned depth, index; bool found = false;
    bool VisitTemplateTypeParmType(TemplateTypeParmType* t) { if (t->getDepth() == depth && t->getIndex() == index) found = true; return true; }
    bool VisitDecltypeType(DecltypeType*) { found = true; return true; }
    bool VisitTypeOfExprType(TypeOfExprType*) { found = true; return true; }
  };
  static bool mentions(QualType t, unsigned depth, unsigned index) {
    Mentions m; m.depth = depth; m.index = index;
    m.TraverseType(t);
    return m.found;
  }
  // N4: a CTAD-formed restrictable specialization at the needed positions.
  // Every candidate that accepts the attempt's count must yield S's value
  // at each needed position from closed written arguments or one certified
  // by-value source, so whichever candidate the judge selects agrees there.
  std::optional<bool> ctadAt(const CtadAttempt& site, const ClassTemplateSpecializationDecl* s, const std::set<unsigned>& positions) {
    if (!site.unsupported.empty()) return ctadFail(site.unsupported);
    if (a.macro(site.range)) return fail("macro");
    if (auto r = a.range(site.range); r && a.crosses(*r)) return fail("macro");
    const auto* named = site.placeholder.getTypePtr()->getTemplateName().getAsTemplateDecl();
    if (isa_and_nonnull<TypeAliasTemplateDecl>(named)) return ctadFail("alias template");
    const auto* td = dyn_cast_or_null<ClassTemplateDecl>(named);
    if (!td || td->getCanonicalDecl() != s->getSpecializedTemplate()->getCanonicalDecl()) return ctadFail("deduced template");
    if (a.ctadUnaccounted.contains(s->getCanonicalDecl()) || a.ctadUnaccounted.contains(td->getCanonicalDecl()))
      return ctadFail("unaccounted placeholder");
    if (!inheritedGate(td,site)) return false;
    if (site.braced) return std::nullopt;
    const bool inherits = inheritsConstructors(td);
    if (inherits && a.model.inheritedCtadGate == "formed by checking compiler") return std::nullopt;
    const auto counts = site.arities();
    const auto accepts = [&](const Arity& r) { return std::any_of(counts.begin(),counts.end(),[&](unsigned n) { return r.accepts(n); }); };
    if (counts.contains(1)) return std::nullopt; // copy deduction candidate
    const auto* definition = td->getTemplatedDecl()->getDefinition();
    if (!definition) return std::nullopt;
    bool declares = false;
    for (const auto* member : definition->decls()) {
      const auto* ctor = dyn_cast<CXXConstructorDecl>(member);
      if (const auto* t = dyn_cast<FunctionTemplateDecl>(member)) ctor = dyn_cast<CXXConstructorDecl>(t->getTemplatedDecl());
      if (!ctor || ctor->isImplicit()) continue;
      declares = true;
      if (accepts(arity(ctor))) return std::nullopt; // implicit guide of the primary
    }
    if (!declares && (!inherits || counts.contains(0))) return std::nullopt; // aggregate or hypothetical C()
    std::vector<const CXXDeductionGuideDecl*> guides;
    const auto name = a.ast.DeclarationNames.getCXXDeductionGuideName(const_cast<ClassTemplateDecl*>(td));
    for (const auto* found : td->getDeclContext()->getRedeclContext()->lookup(name)) {
      const auto* guide = dyn_cast<CXXDeductionGuideDecl>(found);
      if (const auto* t = dyn_cast<FunctionTemplateDecl>(found)) guide = dyn_cast<CXXDeductionGuideDecl>(t->getTemplatedDecl());
      if (!guide || guide->isImplicit() || !accepts(arity(guide))) continue;
      if (!a.user(guide->getLocation())) return std::nullopt;
      guides.push_back(guide);
    }
    if (guides.empty()) return std::nullopt;
    const auto* params = td->getTemplateParameters();
    const auto values = s->getTemplateArgs().asArray();
    std::set<const Decl*> recorded;
    const bool savedOpaque = opaque; opaque = true;
    const auto result = [&]() -> std::optional<bool> {
      for (const auto* guide : guides) {
        if (a.macro(guide->getSourceRange())) return fail("macro");
        if (auto r = a.range(guide->getSourceRange()); r && a.crosses(*r)) return fail("macro");
        const auto loc = guide->getFunctionTypeLoc();
        if (loc.isNull()) return std::nullopt;
        const auto spec = loc.getReturnLoc().getAs<TemplateSpecializationTypeLoc>();
        if (spec.isNull()) return std::nullopt;
        const auto* returned = dyn_cast_or_null<ClassTemplateDecl>(spec.getTypePtr()->getTemplateName().getAsTemplateDecl());
        if (!returned || returned->getCanonicalDecl() != td->getCanonicalDecl()) return std::nullopt;
        for (unsigned i = 0; i < spec.getNumArgs(); ++i) if (spec.getArgLoc(i).getArgument().isPackExpansion()) return std::nullopt;
        if (spec.getQualifierLoc() && !sourceQualifier(spec.getQualifierLoc())) return false;
        const auto* own = guide->getDescribedFunctionTemplate();
        for (const auto i : positions) {
          if (i >= params->size() || i >= values.size()) return std::nullopt;
          const TemplateArgumentLoc* argument = nullptr;
          TemplateArgumentLoc writtenArgument;
          bool fromDefault = false;
          if (i < spec.getNumArgs()) { writtenArgument = spec.getArgLoc(i); argument = &writtenArgument; }
          else {
            const auto* p = params->getParam(i);
            if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) argument = &t->getDefaultArgument();
            else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) argument = &n->getDefaultArgument();
            if (!argument) return std::nullopt;
            fromDefault = true;
          }
          const auto& value = values[i];
          // A guide type parameter T taken by value from exactly one source.
          const TemplateTypeParmType* parameter = nullptr;
          if (!fromDefault && own && argument->getArgument().getKind() == TemplateArgument::Type)
            parameter = dyn_cast<TemplateTypeParmType>(argument->getArgument().getAsType().getTypePtr());
          if (parameter && parameter->getDepth() == own->getTemplateParameters()->getDepth()) {
            std::optional<unsigned> index;
            for (unsigned j = 0; j < guide->getNumParams(); ++j)
              if (mentions(guide->getParamDecl(j)->getType(),parameter->getDepth(),parameter->getIndex())) {
                if (index) return std::nullopt;
                index = j;
              }
            if (!index || *index >= site.args.size()) return std::nullopt;
            for (unsigned j = 0; j <= *index; ++j) if (guide->getParamDecl(j)->isParameterPack()) return std::nullopt;
            const auto declared = guide->getParamDecl(*index)->getType().getCanonicalType().getUnqualifiedType();
            if (declared != QualType(parameter,0).getCanonicalType()) return std::nullopt;
            const auto* source = site.args[*index];
            const auto certified = capture([&] { return deduction(source); });
            if (!certified) return false;
            recorded.insert(certified->begin(),certified->end());
            QualType t = source->getType().getNonReferenceType();
            if (t.isNull() || t->isDependentType() || t->isArrayType() || t->isFunctionType()) return std::nullopt;
            if (value.getKind() != TemplateArgument::Type || !a.ast.hasSameType(value.getAsType(),t.getUnqualifiedType())) return std::nullopt;
            continue;
          }
          // Otherwise the written argument (or the class default) must be
          // closed and equal to S's argument.
          const auto closed = capture([&] { return written(*argument); });
          if (!closed) return false;
          if (!closed->empty()) return std::nullopt;
          const auto& spelled = argument->getArgument();
          if (spelled.getKind() == TemplateArgument::Type) {
            if (value.getKind() != TemplateArgument::Type || !a.ast.hasSameType(value.getAsType(),spelled.getAsType())) return std::nullopt;
          } else if (value.getKind() == TemplateArgument::Integral) {
            std::optional<llvm::APSInt> v;
            if (spelled.getKind() == TemplateArgument::Integral) v = spelled.getAsIntegral();
            else if (spelled.getKind() == TemplateArgument::Expression && !spelled.getAsExpr()->isValueDependent())
              v = spelled.getAsExpr()->getIntegerConstantExpr(a.ast);
            if (!v || !llvm::APSInt::isSameValue(*v,value.getAsIntegral())) return std::nullopt;
          } else return std::nullopt;
        }
      }
      return true;
    }();
    opaque = savedOpaque;
    if (!result || !*result) return result;
    bool fallback = false;
    if (!contextsProvenance(site.contexts,recorded,s,&positions,&fallback)) return false;
    if (fallback) return std::nullopt;
    return true;
  }
  bool provenance(const Decl* d) {
    Budget budget(*this); if (!budget) return false;
    if (!d) return true;
    const TemplateParameterList* params = nullptr;
    if (const auto* f = dyn_cast<FunctionDecl>(d)) {
      if (const auto* p = f->getPrimaryTemplate()) params = p->getTemplateParameters();
    } else if (const auto* c = dyn_cast<ClassTemplateSpecializationDecl>(d)) params = c->getSpecializedTemplate()->getTemplateParameters();
    if (!params) return true;
    d = d->getCanonicalDecl();
    return proof(d,6,[&] {
      // A CTAD-formed specialization is certified through every attempt that
      // deduced it (Part A); the return types of its guide specializations
      // are not further written sites.
      const bool deduced = a.classDeductions.contains(d);
      if (deduced && !deducedClass(cast<ClassTemplateSpecializationDecl>(d))) return false;
      const auto found = a.sites.find(d);
      if (!deduced && (found == a.sites.end() || found->second.empty())) return fail("argument provenance unavailable");
      if (found == a.sites.end()) return true;
      bool ok = true;
      for (const auto& site : found->second) {
        if (a.constrainedAnalysis && site.currentSpecialization) continue;
        if (deduced && std::any_of(site.contexts.begin(),site.contexts.end(),[](const Decl* x) { return isa<CXXDeductionGuideDecl>(x); })) continue;
        const bool savedOpaque = opaque; opaque = true;
        for (const auto& arg : site.arguments) if (!written(arg)) { ok = false; break; }
        if (!ok) break;
        const auto* siteParams = site.alias ? site.alias->getTemplateName().getAsTemplateDecl()->getTemplateParameters() : params;
        for (unsigned i = site.arguments.size(); i < siteParams->size(); ++i) {
          if (site.deductionUnavailable) { ok = fail("deduction provenance unavailable"); break; }
          const auto found = site.deduced.find(i);
          if (found != site.deduced.end()) {
            for (const auto* arg : found->second) if (!deduction(arg)) { ok = false; break; }
          } else {
            const auto* p = siteParams->getParam(i);
            if (p->isTemplateParameterPack()) continue;
            if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) ok = written(t->getDefaultArgument());
            else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) ok = written(n->getDefaultArgument());
            else ok = fail("argument provenance unavailable");
          }
          if (!ok) break;
        }
        if (ok && site.alias) ok = type(QualType(site.alias,0));
        opaque = savedOpaque;
        if (!ok) break;
        for (const auto* enclosing : site.contexts) if (enclosing->getCanonicalDecl() != d && !provenance(enclosing)) { ok = false; break; }
        if (!ok) break;
      }
      return ok;
    });
  }
};
class Vetoes final : public RecursiveASTVisitor<Vetoes> {
  Analysis& a;
  bool before23, nonDependent, nrvo;
  const CXXConstructorDecl* constructor;
public:
  std::string reason;
  Vetoes(Analysis& x, bool dependent, bool classReturn, const CXXConstructorDecl* ctor = nullptr)
      : a(x), before23(!x.ast.getLangOpts().CPlusPlus23), nonDependent(!dependent), nrvo(classReturn), constructor(ctor) {}
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitLambdaExpr(LambdaExpr* e) {
    // D3h removes the entire constructor's mangling context. Keep walking
    // these expressions: other vetoes still apply inside bodies/initializers.
    if (constructor) {
      const auto inside = [&](SourceRange range) {
        return a.sm.isPointWithin(e->getBeginLoc(),range.getBegin(),range.getEnd());
      };
      if (const auto* body = constructor->getBody(); body && inside(body->getSourceRange())) return true;
      for (const auto* init : constructor->inits()) if (inside(init->getSourceRange())) return true;
    }
    reason = "lambda-expression"; return true;
  }
  bool VisitExpr(Expr* e) {
    if (const auto* c = dyn_cast<ConstantExpr>(e); c && c->isImmediateInvocation()) reason = "consteval reference";
    return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    if (!a.model.assumeInstantiationEffects && isa<VarTemplateSpecializationDecl>(e->getDecl()) && !e->isValueDependent())
      reason = "instantiation-effects disabled";
    if (const auto* f = dyn_cast<FunctionDecl>(e->getDecl())) {
      if (f->isImmediateFunction()) reason = "consteval reference";
      if (!a.model.assumeInstantiationEffects && f->getTemplateSpecializationArgs() && !e->isValueDependent()) reason = "instantiation-effects disabled";
    }
    return true;
  }
  bool VisitCallExpr(CallExpr* e) {
    if (const auto* f = e->getDirectCallee(); f && f->isImmediateFunction()) reason = "consteval reference";
    return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) {
    if (e->getConstructor()->isImmediateFunction()) reason = "consteval reference";
    if (!a.model.assumeInstantiationEffects && !e->isTypeDependent() &&
        isa<ClassTemplateSpecializationDecl>(e->getConstructor()->getParent())) reason = "instantiation-effects disabled";
    return true;
  }
  bool VisitReturnStmt(ReturnStmt*) { if (nrvo) reason = "NRVO return"; return true; }
  bool VisitStmt(Stmt* s) {
    if (before23 && nonDependent && isa<GotoStmt,IndirectGotoStmt,CXXTryStmt,AsmStmt>(s)) reason = "implicit constexpr before C++23";
    return true;
  }
  bool VisitVarDecl(VarDecl* d) {
    if (before23 && nonDependent && (d->isStaticLocal() || d->getTLSKind() != VarDecl::TLS_None || !d->getType()->isLiteralType(a.ast)))
      reason = "implicit constexpr before C++23";
    return true;
  }
  bool VisitConceptSpecializationExpr(ConceptSpecializationExpr* e) {
    if (!a.model.assumeInstantiationEffects && !e->isValueDependent()) reason = "instantiation-effects disabled";
    return true;
  }
  bool VisitTypeLoc(TypeLoc l) {
    if (!a.model.assumeInstantiationEffects && !l.getType()->isDependentType() &&
        (l.getType()->getAs<TemplateSpecializationType>() || isa_and_nonnull<ClassTemplateSpecializationDecl>(l.getType()->getAsCXXRecordDecl())))
      reason = "instantiation-effects disabled";
    return true;
  }
};

void closeSystem(Analysis& a) {
  for (std::size_t next = 0; next < a.systemOrder.size(); ++next) {
    const auto from = a.systemOrder[next];
    const auto found = a.edges.find(from);
    if (found != a.edges.end()) for (const auto target : found->second)
      if (a.system.emplace(target,from).second) {
        a.systemOrder.push_back(target);
        if (a.tracing) {
          std::ostringstream out;
          out << "reach " << std::quoted(a.traceNode(target)) << " from=" << std::quoted(a.traceNode(from));
          a.model.discardedArmsTrace.push_back(out.str());
        }
      }
  }
}

// ---- A20 requirement-bounded operations (design §1.3, §4.7 System use) ----
// R and the specification seeds are unchanged. The deferred S1/S2 body seeds
// of a class C in R are issued only for O(C) = K plus the registry operations
// of every root that hands C to the library; anything unattributed fails
// closed (C keeps every body seed, exactly as without A20).
OverloadedOperatorKind operatorKind(std::string_view spelling) {
  for (int k = OO_None+1; k < NUM_OVERLOADED_OPERATORS; ++k)
    if (std::string_view(getOperatorSpelling(static_cast<OverloadedOperatorKind>(k))) == spelling) return static_cast<OverloadedOperatorKind>(k);
  return OO_None;
}
bool comparison(OverloadedOperatorKind k) {
  return k == OO_EqualEqual || k == OO_ExclaimEqual || k == OO_Less || k == OO_Greater ||
      k == OO_LessEqual || k == OO_GreaterEqual || k == OO_Spaceship;
}
// K: constructors, destructor, assignment, conversion functions, unary &,
// comma, class allocation functions, ADL-list names (A6) and deduced
// return types (a probe of such a function instantiates its body).
bool coreOperation(const Analysis& a, const FunctionDecl* f) {
  if (!f) return false;
  if (isa<CXXConstructorDecl,CXXDestructorDecl,CXXConversionDecl>(f)) return true;
  switch (f->getOverloadedOperator()) {
  case OO_Equal: case OO_Comma: case OO_New: case OO_Delete: case OO_Array_New: case OO_Array_Delete: return true;
  case OO_Amp:
    if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && !m->isStatic()) return f->getNumNonObjectParams() == 0;
    return f->getNumParams() == 1;
  default: break;
  }
  if (f->getDeclName().isIdentifier() && a.adlNames.contains(f->getName())) return true;
  for (const auto* g : {f,dyn_cast_or_null<FunctionDecl>(pattern(f))})
    if (g && g->getReturnType()->getContainedDeducedType()) return true;
  return false;
}
struct Operations {
  bool full = false;
  std::string reason;
  std::set<OverloadedOperatorKind> kinds;
  std::set<std::string> entities;
  void fail(std::string why) { if (!full) { full = true; reason = std::move(why); } }
  void join(const Operations& o) {
    if (o.full) fail(o.reason);
    kinds.insert(o.kinds.begin(),o.kinds.end());
  }
};
void boundOperations(Analysis& a, const SystemEvaluations& e) {
  std::map<const CXXRecordDecl*,Operations> ops;
  Operations global;
  if (!a.globalFull.empty()) global.fail(a.globalFull);
  std::vector<const Analysis::Root*> globalRoots;
  std::set<std::size_t> usedDependent;
  std::set<Node> issued;
  std::vector<std::string> globalWhere;
  auto addKinds = [](const LibraryOperation* row, std::set<OverloadedOperatorKind>& out) {
    if (row) for (const auto& op : row->operations) if (const auto k = operatorKind(op); k != OO_None) out.insert(k);
  };
  auto userClass = [&](QualType t) -> const CXXRecordDecl* {
    if (t.isNull()) return nullptr;
    t = a.ast.getCanonicalType(t.getNonReferenceType());
    // A conversion to a function pointer returns what the function returns.
    if (const auto* p = t->getAs<PointerType>()) if (const auto* f = p->getPointeeType()->getAs<FunctionProtoType>()) t = f->getReturnType().getNonReferenceType();
    const auto* r = t->getAsCXXRecordDecl();
    return r && a.user(r->getLocation()) ? r->getCanonicalDecl() : nullptr;
  };
  // Closure parents and root owners, once.
  std::map<const CXXRecordDecl*,std::set<const CXXRecordDecl*>> parents;
  for (const auto& [c,edges] : a.recordEdges) for (const auto& edge : edges)
    if (edge.kind == Analysis::EdgeKind::closure && edge.from && edge.from != c) parents[c].insert(edge.from);
  std::map<const CXXRecordDecl*,std::set<const Decl*>> owners;
  for (const auto& [c,list] : a.roots) for (const auto& r : list) if (const auto* o = e.ownerOf(r.referenced)) owners[c].insert(o);
  std::set<const Decl*> globalOwners;
  // A system edge is attributed when a root of the class, of a class whose
  // closure reaches it, or a global root reaches its owner in the system
  // use graph (Stage 0: every edge is checked, not only the first).
  // Attribution of a system edge (Stage 0 records every edge): to a
  // registered root of C or of a class whose closure reaches C (the library
  // instantiates what it is handed, A6/A20), else to a global root that
  // reaches the edge's owner in the system use graph. Per-edge graph
  // attribution through concept satisfaction and SFINAE is incomplete, so
  // the graph is used for diagnostics only when a class-level root exists.
  enum class Attribution { none, graph, root };
  auto explained = [&](const CXXRecordDecl* c, const Decl* system) {
    const auto* target = e.ownerOf(system);
    std::set<const CXXRecordDecl*> seen{c};
    std::vector<const CXXRecordDecl*> pending{c};
    bool rooted = false;
    for (std::size_t i = 0; i < pending.size(); ++i) {
      if (const auto found = owners.find(pending[i]); found != owners.end() && !found->second.empty()) rooted = true;
      if (const auto found = parents.find(pending[i]); found != parents.end())
        for (const auto* p : found->second) if (seen.insert(p).second) pending.push_back(p);
    }
    if (!target) return rooted ? Attribution::root : Attribution::none;
    if (!rooted || a.tracing) {
      for (const auto* x : seen) if (const auto found = owners.find(x); found != owners.end())
        for (const auto* o : found->second) if (e.reachable(o).contains(target)) return Attribution::graph;
      for (const auto* o : globalOwners) if (e.reachable(o).contains(target)) return Attribution::graph;
    }
    return rooted ? Attribution::root : Attribution::none;
  };
  auto associationState = [&](const CXXRecordDecl* start) {
    Operations state;
    std::set<const CXXRecordDecl*> seen{start};
    std::vector<const CXXRecordDecl*> pending{start};
    for (std::size_t i = 0; i < pending.size(); ++i) {
      const auto* x = pending[i];
      if (const auto found = ops.find(x); found != ops.end()) {
        if (found->second.full && x != start) state.fail("ADL association with " + a.traceName(x));
        state.join(found->second);
      }
      const auto found = a.recordAssociations.find(x);
      if (found == a.recordAssociations.end()) { state.fail("unassociated " + a.traceName(x)); continue; }
      for (const auto* p : found->second) {
        // An association made inside library code (an internal enum or
        // helper specialization naming the class) is bounded by A20 for a
        // class in R: its friends are its operations, already in O(start).
        if (!p) { if (!ops.contains(start)) state.fail("association outside the closure of " + a.traceName(x)); }
        else if (seen.insert(p).second) pending.push_back(p);
      }
    }
    return state;
  };
  auto namespaceState = [&](const DeclContext* ns) {
    Operations state;
    const auto found = a.namespaceAssociations.find(ns);
    if (found == a.namespaceAssociations.end()) state.fail("unknown association");
    else for (const auto* source : found->second) {
      if (!source) state.fail("unknown association");
      else state.join(associationState(source));
    }
    return state;
  };
  auto allowed = [&](const Analysis::Deferred& x) {
    if (coreOperation(a,x.function)) return true;
    const auto op = x.function->getOverloadedOperator();
    Operations unknown; unknown.fail("unknown class");
    const auto found = ops.find(x.owner);
    const auto state = x.kind == Analysis::SeedKind::member ? (found == ops.end() ? unknown : found->second) :
        x.kind == Analysis::SeedKind::friendFunction ? associationState(x.owner) : namespaceState(x.ns);
    return state.full || (op != OO_None && state.kinds.contains(op));
  };
  for (unsigned round = 0;; ++round) {
    // Dependent hand-offs in constraints, or in code reachable from system
    // code (which the judge may instantiate anew), apply to every class.
    bool changed = round == 0;
    for (std::size_t i = 0; i < a.dependentRoots.size(); ++i) {
      if (usedDependent.contains(i)) continue;
      const auto& d = a.dependentRoots[i];
      bool reached = d.constraint;
      for (const auto& n : d.contexts) reached |= a.system.contains(Node{n.decl,false}) || a.system.contains(Node{n.decl,true});
      if (!reached) continue;
      usedDependent.insert(i); changed = true;
      std::string where = d.constraint ? "constraint" : "";
      for (const auto& n : d.contexts) if (a.system.contains(Node{n.decl,false}) || a.system.contains(Node{n.decl,true})) { where = a.traceNode(n); break; }
      globalWhere.push_back("requirement-bounded global root " + d.root.entity + (d.root.failure.empty() ? "" : " (" + d.root.failure + ")") + " in " + where);
      if (!d.root.failure.empty()) global.fail("global " + d.root.failure + " in " + where);
      else { addKinds(d.root.row,global.kinds); global.entities.insert(d.root.entity); }
      globalRoots.push_back(&d.root);
      if (const auto* o = e.ownerOf(d.root.referenced)) globalOwners.insert(o);
    }
    if (!changed) break;
    ops.clear();
    for (const auto* c : a.recordOrder) {
      auto& o = ops[c];
      o.join(global);
      if (c->isLambda()) o.fail("closure type");
      const auto* definition = c->getDefinition();
      if (!definition || definition->isDependentContext()) o.fail("incomplete in the parse");
      else if (definition->isPolymorphic()) o.fail("polymorphic");
      if (a.userSpecializations.contains(c)) o.fail("user specialization of a standard template");
      if (const auto found = a.resultClasses.find(c); found != a.resultClasses.end())
        o.fail("returned to system code by " + a.traceName(found->second) + " " + a.traceLocation(found->second->getLocation()));
      if (const auto found = a.roots.find(c); found != a.roots.end()) for (const auto& r : found->second) {
        if (!r.failure.empty()) o.fail(r.failure);
        else { addKinds(r.row,o.kinds); o.entities.insert(r.entity); }
      }
      if (o.full && !a.tracing) continue;
      if (const auto found = a.recordEdges.find(c); found != a.recordEdges.end()) for (const auto& edge : found->second) {
        if (edge.kind == Analysis::EdgeKind::unattributed) o.fail("unattributed use");
        else if (edge.kind == Analysis::EdgeKind::system) {
          const auto attribution = explained(c,edge.owner);
          if (attribution == Attribution::none) o.fail("unattributed system use in " + Analysis::entityOf(edge.owner));
          if (a.tracing && round == 0)
            a.model.discardedArmsTrace.push_back("A20 edge class=\"" + a.traceName(c) + "\" system=\"" + a.traceName(edge.owner) + "\" attribution=" +
              (attribution == Attribution::graph ? "graph" : attribution == Attribution::root ? "class-root" : "none"));
        }
        if (o.full && !a.tracing) break;
      }
    }
    // Closure classes take the operator kinds of their sources (defaulted
    // members call theirs), all comparisons once one is used, and full
    // seeding from a full source. A user class returned by an operation in
    // O(C) other than C itself (a proxy) is full (Codex finding 1).
    for (bool more = true; more;) {
      more = false;
      for (const auto* c : a.recordOrder) {
        auto& o = ops[c];
        const auto before = std::pair{o.full,o.kinds.size()};
        if (const auto found = parents.find(c); found != parents.end())
          for (const auto* p : found->second) if (const auto source = ops.find(p); source != ops.end()) {
            // A closure type's captures are unnamed members that only its own
            // (seeded) call operator and implicit copy/move/destruction (K)
            // touch; it has no comparisons. Its call results stay covered by
            // the result rule below.
            if (p->isLambda()) continue;
            if (source->second.full) o.fail("closure of " + a.traceName(p));
            o.kinds.insert(source->second.kinds.begin(),source->second.kinds.end());
          }
        if (std::any_of(o.kinds.begin(),o.kinds.end(),comparison))
          for (auto k : {OO_EqualEqual,OO_ExclaimEqual,OO_Less,OO_Greater,OO_LessEqual,OO_GreaterEqual,OO_Spaceship}) o.kinds.insert(k);
        more |= before != std::pair{o.full,o.kinds.size()};
      }
      auto result = [&](const FunctionDecl* f, const CXXRecordDecl* owner, const std::string& why) {
        const auto* r = userClass(f->getReturnType());
        // The library applies further operations (boolean-testable !, &&,
        // conversions) to the results of comparisons and calls, even when
        // they are the owner's own class (Codex review round 2).
        if (!r || (r == owner && !comparison(f->getOverloadedOperator()) && f->getOverloadedOperator() != OO_Call)) return;
        if (auto found = ops.find(r); found != ops.end() && !found->second.full) { found->second.fail(why); more = true; }
      };
      for (const auto& x : a.deferred) if (allowed(x)) result(x.function,x.owner ? x.owner->getCanonicalDecl() : nullptr,"result of " + x.function->getQualifiedNameAsString());
      // Parse-side tripwire (proposal §3.5): an operation the parse's library
      // applies must be in O(C); a miss shows the registry or the roots are
      // wrong for this class, which then keeps every body seed.
      for (const auto* f : a.observed) {
        if (coreOperation(a,f)) continue;
        std::vector<const CXXRecordDecl*> classes;
        if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && !m->isStatic()) classes.push_back(m->getParent()->getCanonicalDecl());
        else if (const auto* m = dyn_cast<CXXMethodDecl>(f)) classes.push_back(m->getParent()->getCanonicalDecl());
        else for (const auto* p : f->parameters()) if (const auto* r = userClass(p->getType())) classes.push_back(r);
        for (const auto* c : classes) if (auto found = ops.find(c); found != ops.end() && !found->second.full &&
            (f->getOverloadedOperator() == OO_None || !found->second.kinds.contains(f->getOverloadedOperator()))) {
          found->second.fail("registry miss: system code calls " + f->getQualifiedNameAsString());
          more = true;
        }
      }
      // Non-template ADL hooks (begin, swap, ...) in associated namespaces.
      for (const auto* f : a.functions)
        if (!isa<CXXMethodDecl>(f) && !a.functionTemplate(f) && a.adlSeed(f) && !f->isOverloadedOperator() &&
            a.associatedNamespaces.contains(Analysis::enclosingNamespace(f->getDeclContext())))
          result(f,nullptr,"result of " + f->getQualifiedNameAsString());
      for (const auto* c : a.recordOrder) if (const auto* definition = c->getDefinition(); definition && !ops[c].full)
        for (const auto* d : definition->decls()) {
          const auto* f = dyn_cast<FunctionDecl>(d);
          if (const auto* t = dyn_cast<FunctionTemplateDecl>(d)) f = t->getTemplatedDecl();
          if (f && (coreOperation(a,f) || ops[c].kinds.contains(f->getOverloadedOperator())))
            result(f,c,"result of " + f->getQualifiedNameAsString());
        }
    }
    // Issue the body seeds now allowed, in deferral order.
    for (const auto& x : a.deferred) {
      const Node node{pattern(x.seed)};
      if (!issued.contains(node) && allowed(x)) { issued.insert(node); a.seed(x.seed); }
    }
    closeSystem(a);
  }
  for (const auto& x : a.deferred) if (const Node node{pattern(x.seed)}; !a.system.contains(node)) a.withheld.insert(node);
  // What the withheld seeds alone would have kept: decisions in it rely on A20.
  std::vector<Node> pending(a.withheld.begin(),a.withheld.end());
  a.released.insert(pending.begin(),pending.end());
  for (std::size_t i = 0; i < pending.size(); ++i)
    if (const auto found = a.edges.find(pending[i]); found != a.edges.end())
      for (const auto& target : found->second)
        if (!a.system.contains(target) && a.released.insert(target).second) pending.push_back(target);
  // Report (design §4.9): narrowed classes with their operations, full ones
  // with the reason; closure types only counted.
  std::size_t narrowed = 0, closures = 0;
  for (const auto* c : a.recordOrder) { narrowed += !ops[c].full; closures += c->isLambda(); }
  std::ostringstream summary;
  summary << "requirement-bounded: classes=" << a.recordOrder.size() << " narrowed=" << narrowed << " full=" << a.recordOrder.size()-narrowed
          << " (closure types " << closures << ") withheld-seeds=" << a.withheld.size();
  if (global.full) summary << " global=full (" << global.reason << ")";
  a.model.requirementBoundedClasses.push_back(summary.str());
  {
    std::set<std::string> seen;
    for (const auto& line : globalWhere) if (seen.insert(line).second) a.model.requirementBoundedClasses.push_back(line);
  }
  for (const auto* c : a.recordOrder) {
    if (c->isLambda()) continue;
    const auto& o = ops[c];
    std::ostringstream line;
    line << "requirement-bounded class " << a.traceName(c) << ' ' << a.traceLocation(c->getLocation()) << ": ";
    if (o.full) line << "full (" << o.reason << ")";
    else {
      line << "narrowed (K";
      for (auto k : o.kinds) line << ' ' << getOperatorSpelling(k);
      line << "; roots";
      for (const auto& entity : o.entities) line << ' ' << entity;
      if (o.entities.empty()) line << " none";
      line << ")";
      if (const auto friends = associationState(c); friends.full) line << "; friends full (" << friends.reason << ")";
    }
    a.model.requirementBoundedClasses.push_back(line.str());
  }
  if (a.tracing) for (const auto& node : a.withheld) a.model.discardedArmsTrace.push_back("A20 withheld " + a.traceNode(node));
}

void decide(Analysis& a) {
  closeSystem(a);
  for (const auto& [at,instances] : a.groups) {
    // Prefer the complete source pattern: Clang may replace discarded instance
    // bodies by empty compound statements with the same source endpoints.
    const Instance* source = &instances.front();
    for (const auto& i : instances) if (i.value < 0) { source = &i; break; }
    auto* s = source->stmt;
    const auto condition = a.range(s->getCond()->getSourceRange());
    if (!condition) continue;
    bool yes = false, no = false;
    std::vector<int> values;
    for (const auto& i : instances) { values.push_back(i.value); yes |= i.value == 1; no |= i.value == 0; }
    for (bool thenArm : {true,false}) {
      // One decision per if-token location. A unanimous value identifies the
      // discarded candidate; without one, the then range represents the kept
      // location (the reason applies to both arms).
      if (yes != no ? thenArm == yes : !thenArm) continue;
      auto* arm = thenArm ? s->getThen() : s->getElse();
      if (!arm) continue;
      auto range = a.range(arm->getSourceRange());
      if (!range) continue;
      // SourceRange ends at the last expression token for expression/return
      // statements. A replacement also owns their terminating semicolon.
      if (!isa<CompoundStmt>(arm) && a.model.text[range->end-1] != ';') {
        const auto next = Lexer::findNextToken(arm->getEndLoc(),a.sm,a.ast.getLangOpts());
        if (next && next->is(tok::semi) && a.user(next->getLocation()) && !a.macro(next->getLocation()))
          range->end = a.offset(next->getLocation())+1;
      }
      ConstexprArm result;
      result.ifOffset = at; result.arm = *range; result.condition = *condition;
      result.thenArm = thenArm; result.chain = !thenArm && isa<IfStmt>(arm);
      result.instances = values;
      result.instanceCount = std::count_if(values.begin(),values.end(),[](int v) { return v >= 0; });
      const auto line = 1 + std::count(a.model.text.begin(),a.model.text.begin()+range->begin,'\n');
      if (static_cast<std::size_t>(line) <= a.model.lineMap.size()) result.original = a.model.lineMap[line-1];
      std::string reason;
      if (!yes && !no) reason = "never instantiated";
      else if (yes && no) reason = "both values";
      if (reason.empty()) {
        for (const auto& i : instances) for (const auto* d : i.contexts) {
          if (a.system.contains(Node{pattern(d)}) && reason.empty()) reason = a.systemReason(pattern(d));
          if (const auto* f = dyn_cast<FunctionDecl>(d)) {
            if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && m->isVirtual() && m->getParent()->isTemplated())
              reason = "virtual member";
            if (isa_and_nonnull<CoroutineBodyStmt>(f->getBody())) reason = "coroutine";
            if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && m->getParent()->isLambda() &&
                m->getParent()->getLambdaCaptureDefault() != LCD_None) reason = "capture-default lambda";
          }
        }
      }
      if (reason.empty() && s->getConditionVariable()) reason = "condition declaration";
      if (reason.empty() && (a.macro(s->getIfLoc()) || a.macro(s->getCond()->getBeginLoc()) || a.macro(arm->getBeginLoc()) ||
                             a.crosses(*condition) || a.crosses(*range))) reason = "macro";
      // A byte copy containing physical newlines cannot assign every inserted
      // token the arm's first line without changing the written condition.
      if (reason.empty() && a.model.text.substr(condition->begin,condition->end-condition->begin).find_first_of("\r\n") != std::string::npos)
        reason = "multiline condition";
      // The tripwire re-spells the condition at the arm's start. A directive
      // between them (#define/#undef of a name the condition spells) could
      // change its meaning there, so the copy would not assert the original.
      if (reason.empty() && condition->end <= range->begin) {
        const auto gap = std::string_view(a.model.text).substr(condition->end,range->begin-condition->end);
        for (std::size_t at = 0; at != std::string_view::npos && reason.empty();) {
          const auto first = gap.find_first_not_of(" \t\f\v",at);
          if (first != std::string_view::npos && gap[first] == '#') reason = "directive before arm";
          at = gap.find('\n',at);
          if (at != std::string_view::npos) ++at;
        }
      }
      if (reason.empty() && std::any_of(a.model.generatedMarkers.begin(),a.model.generatedMarkers.end(),[&](auto marker) {
            return (range->begin < marker.end && marker.begin < range->end) ||
                (condition->begin < marker.end && marker.begin < condition->end);
          })) reason = "marker";
      if (reason.empty()) {
        bool templateContext = false, classReturn = false;
        for (auto* d : source->contexts) {
          if (const auto* f = dyn_cast<FunctionDecl>(d)) {
            templateContext |= f->isTemplated();
            classReturn = f->getReturnType()->isRecordType();
          }
          templateContext |= isa<ClassTemplateDecl,ClassTemplateSpecializationDecl,FunctionTemplateDecl>(d);
        }
        Vetoes veto(a,s->getCond()->isValueDependent(),classReturn && !templateContext);
        veto.TraverseStmt(arm); reason = veto.reason;
      }
      if (reason.empty()) {
        Portable portable{a}; portable.deferMembers = true;
        if (!portable.expr(s->getCond())) reason = portable.reason;
        else {
          for (const auto& i : instances) if (i.value >= 0) {
            Portable resolved(a); resolved.deferredMembers = portable.deferredMembers; resolved.deferredPatterns = portable.deferredPatterns;
            if (!resolved.expr(i.stmt->getCond())) { reason = resolved.reason; break; }
            portable.parameters.insert(resolved.parameters.begin(),resolved.parameters.end());
            portable.categoryOnly &= resolved.categoryOnly;
          }
        }
        if (reason.empty() && !portable.parameters.empty()) {
          portable.category = portable.categoryOnly; portable.deferMembers = false;
          const auto needed = portable.parameters;
          for (const auto& i : instances) if (i.value >= 0)
            if (!portable.contextsProvenance(i.contexts,needed)) { reason = portable.reason; break; }
        }
      }
      if (reason.empty() && a.model.discardedArmsGate != "applied") reason = "gate";
      result.wouldRemove = reason.empty();
      if (result.wouldRemove && !a.released.empty())
        for (const auto& i : instances) for (const auto* d : i.contexts) result.requirementBounded |= a.released.contains(Node{pattern(d)});
      result.reason = reason.empty() ? "discarded in " + std::to_string(result.instanceCount) + " instances" : reason;
      a.model.constexprArms.push_back(std::move(result));
    }
  }
  // An outer dead arm subsumes all nested decisions, before counting bytes.
  auto all = std::move(a.model.constexprArms);
  for (auto& arm : all) {
    bool nested = false;
    for (const auto& outer : all) if (outer.wouldRemove && outer.ifOffset != arm.ifOffset &&
        outer.arm.begin <= arm.ifOffset && arm.arm.end <= outer.arm.end) { nested = true; break; }
    if (!nested) a.model.constexprArms.push_back(arm);
  }
}
// Keep source definitions distinct: partial specializations own constructors,
// and concrete member classes map back to their written member definition.
const CXXRecordDecl* constructorPattern(const CXXRecordDecl* r) {
  if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r)) {
    if (spec->getSpecializationKind() == TSK_ExplicitSpecialization) return r->getCanonicalDecl();
    if (const auto* partial = dyn_cast<ClassTemplatePartialSpecializationDecl>(r)) {
      while (const auto* from = partial->getInstantiatedFromMember()) partial = from;
      return partial->getCanonicalDecl();
    }
    if (const auto* partial = spec->getSpecializedTemplateOrPartial().dyn_cast<ClassTemplatePartialSpecializationDecl*>())
      return constructorPattern(partial);
    const auto* primary = spec->getSpecializedTemplate();
    while (const auto* from = primary->getInstantiatedFromMemberTemplate()) primary = from;
    return primary->getTemplatedDecl()->getCanonicalDecl();
  }
  if (const auto* from = r->getInstantiatedFromMemberClass()) return constructorPattern(from);
  if (const auto* primary = r->getDescribedClassTemplate()) {
    while (const auto* from = primary->getInstantiatedFromMemberTemplate()) primary = from;
    return primary->getTemplatedDecl()->getCanonicalDecl();
  }
  return r->getCanonicalDecl();
}
class Constructors final : public RecursiveASTVisitor<Constructors> {
  Analysis& a;
public:
  std::vector<CXXConstructorDecl*> candidates;
  std::map<const CXXRecordDecl*,std::vector<CXXRecordDecl*>> instances;
  std::set<const CXXRecordDecl*> usingConstructors, unresolvedConstructors, friendClasses;
  // CTAD attempts per target class definition (aliases resolved): their
  // accepted argument counts, or unknown (fail closed).
  struct Attempts { std::set<unsigned> arities; bool unknown = false; };
  std::map<const CXXRecordDecl*,Attempts> deduction;
  std::map<const void*,const DeducedTemplateSpecializationType*> placeholders;
  std::set<const void*> matched;
  std::set<const TemplateDecl*> typeOnly, guideTargets;
  struct Inheriting {
    const CXXRecordDecl* derived;
    const CXXRecordDecl* base;
    bool operator==(const Inheriting&) const = default;
  };
  std::vector<Inheriting> inheriting;
  std::set<const FunctionDecl*> specialized, friends;
  bool unknownInheritingConstructors = false;
  bool unknownDeduction = false, parameterDeduction = false;
  std::set<const TemplateDecl*> templateArguments;
  explicit Constructors(Analysis& analysis) : a(analysis) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitCXXRecordDecl(CXXRecordDecl* r) {
    if (!a.user(r->getLocation()) || r->isDependentContext() || r->isInjectedClassName()) return true;
    const auto* key = constructorPattern(r);
    if (key == r->getCanonicalDecl()) return true;
    auto& found = instances[key];
    auto* canonical = r->getCanonicalDecl();
    if (std::find(found.begin(),found.end(),canonical) == found.end()) found.push_back(canonical);
    if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r); spec && !spec->getDefinition()) {
      llvm::SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
      spec->getSpecializedTemplate()->getPartialSpecializations(partials);
      for (const auto* partial : partials) {
        auto& possible = instances[partial->getCanonicalDecl()];
        if (std::find(possible.begin(),possible.end(),canonical) == possible.end()) possible.push_back(canonical);
      }
    }
    return true;
  }
  bool VisitCXXConstructorDecl(CXXConstructorDecl* c) {
    if (!a.user(c->getLocation()) || c->isImplicit()) return true;
    if (c->getTemplateSpecializationKind() == TSK_ExplicitSpecialization ||
        c->getTemplateSpecializationKind() == TSK_ExplicitInstantiationDeclaration ||
        c->getTemplateSpecializationKind() == TSK_ExplicitInstantiationDefinition)
    {
      specialized.insert(cast<FunctionDecl>(pattern(c)));
      if (const auto* primary = c->getPrimaryTemplate()) specialized.insert(cast<FunctionDecl>(pattern(primary)));
    }
    if (c->getFriendObjectKind() != Decl::FOK_None || pattern(c) != c || !c->getParent()->isDependentContext() ||
        c->getParent()->isLambda() || c->isDefaultConstructor() || c->isCopyOrMoveConstructor()) return true;
    bool enclosing = false;
    for (auto* d = c->getParent(); d; d = dyn_cast<CXXRecordDecl>(d->getDeclContext()))
      enclosing |= d->getDescribedClassTemplate() || isa<ClassTemplatePartialSpecializationDecl>(d);
    if (!enclosing) return true;
    const auto* own = c->getDescribedFunctionTemplate();
    if (!c->getTrailingRequiresClause() && !(own && own->getTemplateParameters()->getRequiresClause())) return true;
    if (std::find(candidates.begin(),candidates.end(),c) == candidates.end()) candidates.push_back(c);
    return true;
  }
  template<class Using> bool inheritingUsing(Using* d) {
    if (!a.user(d->getLocation()) || d->getDeclName().getNameKind() != DeclarationName::CXXConstructorName) return true;
    const auto* owner = dyn_cast<CXXRecordDecl>(d->getDeclContext());
    if (!owner) { unknownInheritingConstructors = true; return true; }
    usingConstructors.insert(constructorPattern(owner));
    const auto q = d->getQualifier();
    const Type* type = q ? q.getAsType() : nullptr;
    const auto* base = type ? type->getAsCXXRecordDecl() : nullptr;
    if (const auto* spec = type ? type->getAs<TemplateSpecializationType>() : nullptr) {
      if (const auto* t = dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl())) {
        llvm::SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
        t->getPartialSpecializations(partials);
        if (type->isDependentType() && !partials.empty()) {
          // Selection of a dependent partial remains unresolved, even if
          // some instantiations of the derived class happen to be available.
          unresolvedConstructors.insert(constructorPattern(t->getTemplatedDecl()));
          for (const auto* partial : partials) unresolvedConstructors.insert(constructorPattern(partial));
          return true;
        }
        if (!base) base = t->getTemplatedDecl();
      }
    }
    if (!base) { unknownInheritingConstructors = true; return true; }
    const Inheriting edge{owner->getCanonicalDecl(),base->getCanonicalDecl()};
    if (std::find(inheriting.begin(),inheriting.end(),edge) == inheriting.end()) inheriting.push_back(edge);
    return true;
  }
  bool VisitUsingDecl(UsingDecl* d) { return inheritingUsing(d); }
  bool VisitUnresolvedUsingValueDecl(UnresolvedUsingValueDecl* d) { return inheritingUsing(d); }
  void add(const CXXRecordDecl* r, const CtadAttempt* attempt, bool ifAbsent) {
    if (ifAbsent && deduction.contains(r)) return;
    auto& x = deduction[r];
    if (!attempt || !attempt->unsupported.empty()) x.unknown = true;
    else for (const auto n : attempt->arities()) x.arities.insert(n);
  }
  void deductionTarget(const TemplateDecl* t, const CtadAttempt* attempt = nullptr, bool ifAbsent = false) {
    std::set<const TemplateDecl*> visited;
    while (t && visited.insert(t).second) {
      if (const auto* c = dyn_cast<ClassTemplateDecl>(t)) {
        add(constructorPattern(c->getTemplatedDecl()),attempt,ifAbsent);
        return;
      }
      if (isa<TemplateTemplateParmDecl>(t)) { parameterDeduction = true; return; }
      const auto* alias = dyn_cast<TypeAliasTemplateDecl>(t);
      if (!alias) break;
      const auto underlying = alias->getTemplatedDecl()->getUnderlyingType();
      if (const auto* spec = underlying->getAs<TemplateSpecializationType>()) {
        t = spec->getTemplateName().getAsTemplateDecl();
        continue;
      }
      if (const auto* r = underlying->getAsCXXRecordDecl()) {
        add(constructorPattern(r),attempt,ifAbsent);
        return;
      }
      // Aliases such as typename T::value_type or decltype(expr) are passed
      // to detection helpers too, but are not deducible templates. They do
      // not contribute any class constructor to the possible CTAD targets.
      return;
    }
    unknownDeduction = true;
  }
  bool parameterRoot(TemplateName name) {
    if (isa_and_nonnull<TemplateTemplateParmDecl>(name.getAsTemplateDecl()) ||
        name.getAsSubstTemplateTemplateParmPack()) return true;
    // Qualified/dependent names can retain their parameter root in a
    // specialization in the qualifier, rather than as a TemplateDecl.
    return parameterQualifier(name.getQualifier());
  }
  bool parameterQualifier(NestedNameSpecifier q) {
    if (q.getKind() != NestedNameSpecifier::Kind::Type) return false;
    if (const auto* type = q.getAsType()) {
      if (const auto* spec = dyn_cast<TemplateSpecializationType>(type))
        return parameterRoot(spec->getTemplateName());
      if (const auto* dep = dyn_cast<DependentNameType>(type))
        return parameterQualifier(dep->getQualifier());
    }
    return false;
  }
  void templateArgument(const TemplateArgument& arg) {
    if (arg.getKind() == TemplateArgument::Pack) {
      for (const auto& element : arg.pack_elements()) templateArgument(element);
      return;
    }
    if (arg.getKind() != TemplateArgument::Template && arg.getKind() != TemplateArgument::TemplateExpansion) return;
    const auto* decl = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl();
    if (isa_and_nonnull<ClassTemplateDecl,TypeAliasTemplateDecl>(decl)) templateArguments.insert(decl);
  }
  bool VisitClassTemplateSpecializationDecl(ClassTemplateSpecializationDecl* d) {
    for (const auto& arg : d->getTemplateArgs().asArray()) templateArgument(arg);
    return true;
  }
  bool VisitVarTemplateSpecializationDecl(VarTemplateSpecializationDecl* d) {
    for (const auto& arg : d->getTemplateArgs().asArray()) templateArgument(arg);
    return true;
  }
  bool VisitFunctionDecl(FunctionDecl* d) {
    if (const auto* args = d->getTemplateSpecializationArgs())
      for (const auto& arg : args->asArray()) templateArgument(arg);
    return true;
  }
  bool TraverseTemplateArgument(const TemplateArgument& arg) {
    templateArgument(arg);
    return RecursiveASTVisitor::TraverseTemplateArgument(arg);
  }
  bool TraverseTemplateArgumentLoc(const TemplateArgumentLoc& arg) {
    templateArgument(arg.getArgument());
    return RecursiveASTVisitor::TraverseTemplateArgumentLoc(arg);
  }
  void finishDeductionTargets() {
    // Arguments can occur after a placeholder. Collect once over the whole TU,
    // including defaults and uninstantiated/system templates, before applying.
    // Every placeholder must belong to a recognized attempt; otherwise its
    // target's arity is unknown. So are placeholders only seen as types and
    // guide specializations without any recognized attempt.
    std::set<const TemplateDecl*> located;
    for (const auto& [data,type] : placeholders) {
      if (parameterRoot(type->getTemplateName())) { parameterDeduction = true; continue; }
      const auto* t = type->getTemplateName().getAsTemplateDecl();
      located.insert(t);
      if (!matched.contains(data)) deductionTarget(t);
    }
    for (const auto* t : typeOnly) if (!located.contains(t)) deductionTarget(t);
    if (parameterDeduction) for (const auto* target : templateArguments) deductionTarget(target);
    for (const auto* t : guideTargets) deductionTarget(t,nullptr,true);
  }
  bool VisitDeducedTemplateSpecializationType(DeducedTemplateSpecializationType* t) {
    // Traverse types/TypeLocs throughout the TU, including system code and
    // uninstantiated templates. The context's allocation inventory also holds
    // abandoned speculative parser types, which are not evidence of CTAD.
    if (parameterRoot(t->getTemplateName())) parameterDeduction = true;
    else typeOnly.insert(t->getTemplateName().getAsTemplateDecl());
    return true;
  }
  bool VisitDeducedTemplateSpecializationTypeLoc(DeducedTemplateSpecializationTypeLoc l) {
    placeholders.emplace(l.getOpaqueData(),l.getTypePtr());
    return true;
  }
  void attempt(std::optional<CtadAttempt> c) {
    if (!c) return;
    matched.insert(c->placeholder.getOpaqueData());
    const auto name = c->placeholder.getTypePtr()->getTemplateName();
    if (parameterRoot(name)) { parameterDeduction = true; return; }
    // The judge's system headers are not the parse's: unknown arity there.
    if (!a.user(c->range.getBegin()) || a.sm.isInSystemHeader(c->range.getBegin())) c->unsupported = "system code";
    deductionTarget(name.getAsTemplateDecl(),&*c);
  }
  bool VisitVarDecl(VarDecl* d) { attempt(ctadAttempt(static_cast<const Decl*>(d))); return true; }
  bool VisitCXXFunctionalCastExpr(CXXFunctionalCastExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitCXXTemporaryObjectExpr(CXXTemporaryObjectExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitCXXUnresolvedConstructExpr(CXXUnresolvedConstructExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  bool VisitCXXNewExpr(CXXNewExpr* e) { attempt(ctadAttempt(static_cast<const Expr*>(e))); return true; }
  // D3h conditions 4/5 (amended 2026-12-04): a removed constructor's implicit
  // or inherited guide has the constructor's parameters, so it is never
  // viable at an attempt whose argument count it cannot accept, on any
  // compiler, with or without P2582.
  std::string deductionReason(const CXXRecordDecl* r, const CXXConstructorDecl* c) const {
    if (unknownDeduction) return "unresolved target";
    const auto found = deduction.find(constructorPattern(r));
    if (found == deduction.end()) return {};
    if (found->second.unknown) return "unknown arity";
    const auto range = arity(c);
    if (range.unbounded) return "parameter pack or ellipsis";
    for (const auto n : found->second.arities) if (range.accepts(n)) return "arity " + std::to_string(n);
    return {};
  }
  bool VisitCXXDeductionGuideDecl(CXXDeductionGuideDecl* d) {
    // Merely declaring implicit guides (also triggered by explicit guides or
    // alias declarations) does not mean any deduction took place. A guide
    // specialization, even an unselected candidate, does establish deduction;
    // a target without any recognized attempt then has unknown arity.
    if (d->isUsed() || d->isReferenced() ||
        (d->isImplicit() && d->getTemplateSpecializationInfo()))
      guideTargets.insert(d->getDeducedTemplate());
    return true;
  }
  bool VisitFriendDecl(FriendDecl* d) {
    if (const auto* c = dyn_cast_or_null<CXXConstructorDecl>(d->getFriendDecl())) {
      friends.insert(cast<FunctionDecl>(pattern(c)));
      if (const auto q = c->getQualifier(); q && q.getAsType())
        if (const auto* r = q.getAsType()->getAsCXXRecordDecl()) friendClasses.insert(constructorPattern(r));
    }
    if (const auto* t = dyn_cast_or_null<FunctionTemplateDecl>(d->getFriendDecl())) friends.insert(cast<FunctionDecl>(pattern(t)));
    return true;
  }
};
// The class is incomplete at the tripwire. Follow constexpr initializers as
// well as directly written names, before invoking the shared D3g classifier.
class ConjunctNames final : public RecursiveASTVisitor<ConjunctNames> {
  Analysis& a;
  const CXXRecordDecl* owner;
  const TemplateParameterList* own;
  std::set<const VarDecl*> visited;
public:
  std::string reason;
  ConjunctNames(Analysis& analysis, const CXXRecordDecl* r, const TemplateParameterList* p) : a(analysis), owner(r), own(p) {}
  bool VisitTypeLoc(TypeLoc l) {
    const auto* record = l.getType()->getAsCXXRecordDecl();
    const auto* spec = l.getType()->getAs<TemplateSpecializationType>();
    const auto* named = spec ? dyn_cast_or_null<ClassTemplateDecl>(spec->getTemplateName().getAsTemplateDecl()) : nullptr;
    for (const auto* r = owner; r; r = dyn_cast<CXXRecordDecl>(r->getDeclContext())) {
      if (record && constructorPattern(record) == constructorPattern(r)) reason = "conjunct names class";
      const auto* primary = r->getDescribedClassTemplate();
      if (const auto* partial = dyn_cast<ClassTemplatePartialSpecializationDecl>(r)) primary = partial->getSpecializedTemplate();
      if (primary && named && constructorPattern(primary->getTemplatedDecl()) == constructorPattern(named->getTemplatedDecl()))
        reason = "conjunct names class";
    }
    return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    const auto* d = e->getDecl();
    if (own) for (const auto* p : *own) if (d == p) reason = "constructor template parameter";
    if (const auto* m = dyn_cast<CXXMethodDecl>(d); m && constructorPattern(m->getParent()) == constructorPattern(owner))
      reason = "conjunct needs complete class";
    if (const auto* v = dyn_cast<VarDecl>(d); v && a.user(v->getLocation()) && !v->isStaticDataMember())
      reason = "conjunct uses non-member variable";
    if (const auto* v = dyn_cast<VarDecl>(d); v && v->isStaticDataMember()) {
      if (!v->isConstexpr() || !v->getInit()) reason = "conjunct needs complete class";
      else if (visited.insert(v).second) TraverseStmt(const_cast<Expr*>(v->getInit()));
    }
    return true;
  }
};
void conjuncts(Expr* e, std::vector<Expr*>& out) {
  e = e->IgnoreParens();
  if (const auto* b = dyn_cast<BinaryOperator>(e); b && b->getOpcode() == BO_LAnd) {
    conjuncts(b->getLHS(),out); conjuncts(b->getRHS(),out);
  } else out.push_back(e);
}
std::optional<EditRange> constructorRange(Analysis& a, const CXXConstructorDecl* c) {
  const Decl* d = c->getDescribedFunctionTemplate() ? static_cast<const Decl*>(c->getDescribedFunctionTemplate()) : c;
  auto range = a.range(d->getSourceRange());
  if (range && a.model.text[range->end-1] != '}') {
    const auto next = Lexer::findNextToken(d->getEndLoc(),a.sm,a.ast.getLangOpts());
    if (next && next->is(tok::semi) && a.user(next->getLocation())) range->end = a.offset(next->getLocation())+1;
  }
  return range;
}
// Constraint probing must neither diagnose the original program nor change its
// parse-success flag. Clang's error trap still observes suppressed hard errors
// from nested instantiations (which a SFINAETrap alone does not catch).
struct ConstraintDiagnostics {
  DiagnosticsEngine& diagnostics;
  bool suppressed;
  DiagnosticErrorTrap errors;
  explicit ConstraintDiagnostics(DiagnosticsEngine& d) : diagnostics(d), suppressed(d.getSuppressAllDiagnostics()), errors(d) {
    diagnostics.setSuppressAllDiagnostics(true);
  }
  ~ConstraintDiagnostics() { diagnostics.setSuppressAllDiagnostics(suppressed); }
};
void decideConstructors(Analysis& a, Sema& sema, Constructors& found) {
  std::map<Node,std::vector<const Decl*>> uses;
  for (const auto& use : a.classUses) if (!use.current) uses[use.source].push_back(use.target);
  std::map<const Decl*,std::pair<std::size_t,std::string>> exposed;
  // A direct S3 seed precedes every reference edge. The remaining reasons use
  // D3g's BFS discovery order, including ties, rather than pointer ordering.
  for (std::size_t i = 0; i < a.systemOrder.size(); ++i) {
    const auto node = a.systemOrder[i];
    if (!node.specification && !a.system.at(node).decl)
      if (const auto* r = dyn_cast<CXXRecordDecl>(node.decl)) exposed.emplace(constructorPattern(r),std::pair{i,a.systemReason(node)});
  }
  for (std::size_t i = 0; i < a.systemOrder.size(); ++i) {
    const auto node = a.systemOrder[i];
    if (const auto it = uses.find(node); it != uses.end())
      for (const auto* target : it->second) exposed.emplace(target,std::pair{a.systemOrder.size()+i,a.systemReason(node)});
  }
  for (auto* c : found.candidates) {
    auto* owner = c->getParent();
    const auto* key = constructorPattern(owner);
    const auto classRange = a.range(owner->getSourceRange());
    const auto declaration = constructorRange(a,c);
    ConstrainedConstructor result;
    result.classDefinition = classRange.value_or(EditRange{}); result.className = owner->getQualifiedNameAsString();
    const auto line = a.sm.getSpellingLineNumber(a.sm.getExpansionLoc(c->getLocation()));
    if (line && line <= a.model.lineMap.size()) result.original = a.model.lineMap[line-1];
    std::string reason = !classRange || !declaration ? "declaration range unavailable" : "";
    for (const auto* redecl : c->redecls()) {
      const auto* ctor = cast<CXXConstructorDecl>(redecl);
      auto range = constructorRange(a,ctor);
      if (!range) { reason = "declaration range unavailable"; continue; }
      if (std::find(result.declarations.begin(),result.declarations.end(),*range) == result.declarations.end()) result.declarations.push_back(*range);
      if (a.macro(ctor->getSourceRange()) || a.crosses(*range)) reason = "macro or source directive";
      Vetoes veto(a,true,false,ctor);
      if (const auto* t = ctor->getDescribedFunctionTemplate()) veto.TraverseDecl(const_cast<FunctionTemplateDecl*>(t));
      else veto.TraverseDecl(const_cast<CXXConstructorDecl*>(ctor));
      if (!veto.reason.empty()) reason = veto.reason;
    }
    // Canonical declaration first, then out-of-line definitions by identity.
    std::sort(result.declarations.begin(),result.declarations.end(),[](auto x,auto y) { return x.begin < y.begin; });
    if (result.declarations.empty() && declaration) result.declarations.push_back(*declaration);
    if (reason.empty() && found.unknownDeduction) reason = "class template argument deduction: unresolved target";
    if (reason.empty() && !isa<ClassTemplatePartialSpecializationDecl>(owner))
      if (const auto why = found.deductionReason(owner,c); !why.empty()) reason = "class template argument deduction: " + why;
    if (reason.empty() && (found.specialized.contains(c) || found.friends.contains(c) || found.friendClasses.contains(key))) reason = "constructor specialization, instantiation or friend";
    if (reason.empty()) {
      const std::pair<std::size_t,std::string>* first = nullptr;
      for (const auto* r = owner; r; r = dyn_cast<CXXRecordDecl>(r->getDeclContext()))
        if (const auto it = exposed.find(constructorPattern(r)); it != exposed.end())
          if (!first || it->second.first < first->first) first = &it->second;
      if (first) reason = first->second;
    }
    const auto& instances = found.instances[key];
    result.specializationCount = instances.size();
    if (reason.empty() && instances.empty()) reason = "never specialized";
    std::vector<Expr*> operands;
    const auto* own = c->getDescribedFunctionTemplate();
    if (own) if (auto* e = own->getTemplateParameters()->getRequiresClause()) conjuncts(e,operands);
    if (auto constraint = c->getTrailingRequiresClause()) conjuncts(const_cast<Expr*>(constraint.ConstraintExpr),operands);
    std::string tried;
    bool truncated = false;
    // Do not change any AST-derived retention inputs while doing substitution.
    if (reason.empty()) for (auto* operand : operands) {
      std::string operandReason;
      const auto range = a.range(operand->getSourceRange());
      const auto attempt = [&] {
        if (!range || a.macro(operand->getSourceRange()) || a.crosses(*range)) { operandReason = "macro or source directive"; return false; }
        ConjunctNames names(a,owner,own ? own->getTemplateParameters() : nullptr); names.TraverseStmt(operand);
        if (!names.reason.empty()) { operandReason = names.reason; return false; }
        Portable portable(a); portable.deferMembers = true;
        if (!portable.expr(operand)) { operandReason = portable.reason; return false; }
        bool memberParameter = false;
        if (own) for (const auto* param : *own->getTemplateParameters()) memberParameter |= portable.parameters.contains(param);
        if (memberParameter) { operandReason = "constructor template parameter"; return false; }
        bool dead = true;
        // A fresh nested requirement prevents Sema's per-entity satisfaction
        // cache from confusing different conjuncts of the same declaration.
        ConstraintSatisfaction initial;
        auto* requirement = new (a.ast) concepts::NestedRequirement(a.ast,operand,initial);
        for (auto* instance : instances) {
          Portable arguments(a); arguments.category = portable.categoryOnly;
          if (!portable.parameters.empty()) {
            std::vector<const Decl*> chain;
            for (const auto* r = instance; r; r = dyn_cast<CXXRecordDecl>(r->getDeclContext())) chain.push_back(r);
            if (!arguments.contextsProvenance(chain,portable.parameters)) { operandReason = arguments.reason; dead = false; break; }
          }
          if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(instance)) {
            if (!spec->getDefinition()) {
              llvm::SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
              spec->getSpecializedTemplate()->getPartialSpecializations(partials);
              if (!partials.empty()) { operandReason = "specialization definition unavailable"; dead = false; break; }
            }
          }
          ConstraintDiagnostics diagnostics(sema.getDiagnostics());
          Sema::ContextRAII context(sema,instance);
          LocalInstantiationScope scope(sema);
          Sema::SFINAETrap trap(sema,true);
          const auto args = sema.getTemplateInstantiationArgs(instance,nullptr,true,std::nullopt,false,nullptr,true);
          ConstraintSatisfaction satisfaction;
          Expr* converted = nullptr;
          AssociatedConstraint constraint(operand);
          const bool error = sema.CheckConstraintSatisfaction(requirement,{constraint},args,operand->getSourceRange(),satisfaction,nullptr,&converted);
          if (error || trap.hasErrorOccurred() || diagnostics.errors.hasErrorOccurred() || satisfaction.ContainsErrors || satisfaction.HasSubstitutionFailure()) {
            operandReason = "conjunct evaluation unavailable"; dead = false; break;
          }
          if (!converted || converted->isValueDependent()) { operandReason = "conjunct evaluation unavailable"; dead = false; break; }
          Portable substituted(a); substituted.deferredMembers = portable.deferredMembers; substituted.deferredPatterns = portable.deferredPatterns;
          if (!substituted.expr(converted)) { operandReason = substituted.reason; dead = false; break; }
          if (satisfaction.IsSatisfied) { operandReason = "conjunct satisfied in a specialization"; dead = false; break; }
        }
        if (dead) {
          result.deadConjunct = *range; result.deadText = a.model.text.substr(range->begin,range->end-range->begin);
          return true;
        }
        return false;
      };
      const bool dead = attempt();
      if (dead) operandReason = "dead in every specialization";
      if (!truncated) {
        auto text = range ? a.model.text.substr(range->begin,range->end-range->begin) : "<unavailable>";
        for (auto& c : text) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (text.size() > 160) text = text.substr(0,157) + "...";
        if (operandReason.size() > 320) operandReason = operandReason.substr(0,317) + "...";
        const auto entry = (tried.empty() ? ": " : "; ") + text + ": " + operandReason;
        if (tried.size()+entry.size() > 2048) { tried += "; ..."; truncated = true; }
        else tried += entry;
      }
      if (dead) break;
    }
    if (reason.empty() && !result.deadConjunct) reason = "no dead conjunct" + tried;
    result.wouldRemove = reason.empty(); result.reason = reason.empty() ? "tried" + tried : reason;
    a.model.constrainedConstructors.push_back(std::move(result));
  }
  const auto declaredConstructors = [](const CXXRecordDecl* r) {
    std::vector<const CXXConstructorDecl*> declared;
    if (const auto* definition = r->getDefinition()) r = definition;
    // ctors() skips constructor templates; all three conditions count them.
    for (const auto* member : r->decls()) {
      if (const auto* ctor = dyn_cast<CXXConstructorDecl>(member)) declared.push_back(ctor);
      else if (const auto* t = dyn_cast<FunctionTemplateDecl>(member))
        if (const auto* ctor = dyn_cast<CXXConstructorDecl>(t->getTemplatedDecl())) declared.push_back(ctor);
    }
    return declared;
  };
  const auto removed = [&](const CXXConstructorDecl* ctor) {
    const auto* canonical = pattern(ctor);
    for (std::size_t j = 0; j < found.candidates.size(); ++j)
      if (found.candidates[j] == canonical) return a.model.constrainedConstructors[j].wouldRemove;
    return false;
  };
  const auto inheritable = [](const CXXConstructorDecl* ctor) {
    return ctor->getDescribedFunctionTemplate() || (!ctor->isDefaultConstructor() && !ctor->isCopyOrMoveConstructor());
  };
  const auto name = [&](const CXXRecordDecl* r) {
    std::string text;
    llvm::raw_string_ostream out(text);
    r->getNameForDiagnostic(out,a.ast.getPrintingPolicy(),true);
    return text;
  };
  const auto inheritanceReason = [&](const CXXConstructorDecl* c, bool inheritingSurvivor, bool constexprSurvivor) -> std::string {
    const auto* key = constructorPattern(c->getParent());
    if (found.usingConstructors.contains(key)) return "inheriting constructors";
    if (found.unknownInheritingConstructors || found.unresolvedConstructors.contains(key)) return "inheriting constructors: unresolved";
    for (const auto& edge : found.inheriting) {
      if (constructorPattern(edge.base) != key) continue;
      const auto* derivedKey = constructorPattern(edge.derived);
      const auto* derivedTemplate = dyn_cast<ClassTemplateSpecializationDecl>(edge.derived);
      auto why = found.deductionReason(edge.derived,c);
      if (why.empty() && derivedTemplate) why = found.deductionReason(derivedTemplate->getSpecializedTemplate()->getTemplatedDecl(),c);
      if (!why.empty()) return "inheriting constructors: CTAD on " + name(edge.derived) + " (" + why + ")";
      if (!inheritingSurvivor) return "inheriting constructors: no inheritable survivor";
      if (found.unresolvedConstructors.contains(derivedKey) ||
          std::any_of(found.inheriting.begin(),found.inheriting.end(),[&](const auto& next) { return constructorPattern(next.base) == derivedKey; }))
        return "inheriting constructors: chain";
      if (edge.derived->isDependentContext()) {
        // Check the written relationship for CTAD/chains, and each formed D
        // below. An uninstantiated D cannot certify its base specialization.
        const auto& derivedInstances = found.instances[derivedKey];
        if (derivedInstances.empty()) return "inheriting constructors: unresolved";
        for (const auto* instance : derivedInstances)
          if (std::none_of(found.inheriting.begin(),found.inheriting.end(),[&](const auto& concrete) {
                return concrete.derived == instance && constructorPattern(concrete.base) == key && !concrete.base->isDependentContext();
              })) return "inheriting constructors: unresolved";
        continue;
      }
      const auto& baseInstances = found.instances[key];
      if (std::find(baseInstances.begin(),baseInstances.end(),edge.base) == baseInstances.end()) return "inheriting constructors: unresolved";
      if (c->isConstexpr()) {
        bool own = false, literal = false;
        for (const auto* ctor : declaredConstructors(edge.derived)) if (!ctor->isImplicit() && !removed(ctor)) {
          own = true;
          literal |= ctor->isConstexpr() && !ctor->isCopyOrMoveConstructor();
        }
        if (!literal && (own || !constexprSurvivor)) return "inheriting constructors: literal type of " + name(edge.derived);
      }
    }
    return {};
  };
  // Conditions 2/3/4 see the whole proposed removal set. Keep in discovery
  // order, then repeat: keeping a derived constructor can hide an inherited
  // constexpr survivor and require keeping a base constructor too.
  bool changed;
  do {
    changed = false;
    for (std::size_t i = 0; i < found.candidates.size(); ++i) {
      auto& result = a.model.constrainedConstructors[i];
      if (!result.wouldRemove) continue;
      const auto* c = found.candidates[i];
      bool survivor = false, literal = false, inherited = false, constexprInherited = false;
      for (const auto* other : declaredConstructors(c->getParent())) if (!other->isImplicit() && !removed(other)) {
        survivor = true;
        literal |= other->isConstexpr() && !other->isCopyOrMoveConstructor();
        inherited |= inheritable(other);
        constexprInherited |= other->isConstexpr() && inheritable(other);
      }
      std::string reason;
      if (!survivor) reason = "last user-declared constructor";
      else if (c->isConstexpr() && !literal) reason = "literal-type constexpr constructor";
      else reason = inheritanceReason(c,inherited,constexprInherited);
      if (!reason.empty()) {
        result.wouldRemove = false; result.reason = reason + "; " + result.reason; changed = true;
      }
    }
  } while (changed);
}

// D3i uses declaration identity, including definitions written out of line.
// Follow member-template origins as well as function specializations: an
// instantiated declaration with an attached pattern is not a completed body.
const FunctionDecl* bodyPattern(const FunctionDecl* f) {
  for (;;) {
    const FunctionDecl* next = cast<FunctionDecl>(pattern(f));
    if (const auto* t = f->getPrimaryTemplate()) next = cast<FunctionDecl>(pattern(t));
    else if (const auto* from = f->getInstantiatedFromMemberFunction()) next = from->getCanonicalDecl();
    if (next == f->getCanonicalDecl()) return next;
    f = next;
  }
}
bool explicitTemplateUse(TemplateSpecializationKind kind) {
  return kind == TSK_ExplicitInstantiationDeclaration || kind == TSK_ExplicitInstantiationDefinition ||
         kind == TSK_ExplicitSpecialization;
}
class Bodies final : public RecursiveASTVisitor<Bodies> {
  Analysis& a;
public:
  std::vector<const FunctionDecl*> candidates;
  std::set<const FunctionDecl*> instantiated, specialized;
  std::set<const CXXRecordDecl*> explicitClasses;
  explicit Bodies(Analysis& analysis) : a(analysis) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitCXXRecordDecl(CXXRecordDecl* r) {
    if (!a.user(r->getLocation())) return true;
    if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r);
        spec && !isa<ClassTemplatePartialSpecializationDecl>(spec) && explicitTemplateUse(spec->getSpecializationKind())) {
      explicitClasses.insert(constructorPattern(r));
      // An explicit class specialization has its own identity. Keep the
      // source primary too rather than infer a closed specialization set.
      explicitClasses.insert(constructorPattern(spec->getSpecializedTemplate()->getTemplatedDecl()));
      if (spec->getSpecializationKind() == TSK_ExplicitSpecialization) {
        llvm::SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
        spec->getSpecializedTemplate()->getPartialSpecializations(partials);
        for (const auto* partial : partials) explicitClasses.insert(constructorPattern(partial));
      }
    }
    if (const auto* info = r->getMemberSpecializationInfo();
        info && explicitTemplateUse(info->getTemplateSpecializationKind()))
      explicitClasses.insert(constructorPattern(r));
    return true;
  }
  bool VisitFunctionDecl(FunctionDecl* f) {
    if (!a.user(f->getLocation()) || f->isImplicit()) return true;
    const auto* key = bodyPattern(f);
    if (explicitTemplateUse(f->getTemplateSpecializationKind())) specialized.insert(key);
    const auto* definition = f->getDefinition();
    if (f->getCanonicalDecl() != key && definition && !definition->isDependentContext() &&
        !definition->instantiationIsPending() && !definition->willHaveBody() &&
        !definition->isLateTemplateParsed() && definition->doesThisDeclarationHaveABody())
      instantiated.insert(key);
    if (f->getCanonicalDecl() != key || !f->doesThisDeclarationHaveABody() ||
        f->isDefaulted() || f->isDeleted() || explicitTemplateUse(f->getTemplateSpecializationKind())) return true;
    bool eligible = f->getDescribedFunctionTemplate();
    for (auto* context = f->getDeclContext(); context; context = context->getParent()) {
      if (context->isFunctionOrMethod()) return true; // Includes nested local classes.
      if (const auto* r = dyn_cast<CXXRecordDecl>(context)) {
        if (r->isLambda() || r->isLocalClass()) return true;
        eligible |= r->getDescribedClassTemplate() || isa<ClassTemplatePartialSpecializationDecl>(r);
      }
    }
    if (f->getFriendObjectKind() != Decl::FOK_None && isa<CXXRecordDecl>(f->getLexicalDeclContext())) return true;
    if (eligible && std::find(candidates.begin(),candidates.end(),f) == candidates.end()) candidates.push_back(f);
    return true;
  }
};
// Like D3g, dropping definition-time instantiations requires A11. The
// other arm vetoes concern substatements and do not apply to a whole body.
class BodyEffects final : public RecursiveASTVisitor<BodyEffects> {
public:
  bool blocked = false;
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    if (e->isValueDependent()) return true;
    if (isa<VarTemplateSpecializationDecl>(e->getDecl())) blocked = true;
    if (const auto* f = dyn_cast<FunctionDecl>(e->getDecl()); f && f->getTemplateSpecializationArgs()) blocked = true;
    return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) {
    if (!e->isTypeDependent() && isa<ClassTemplateSpecializationDecl>(e->getConstructor()->getParent())) blocked = true;
    return true;
  }
  // Non-dependent member references (c.size(), x.op(), static members through
  // an object) can instantiate members of class template specializations or
  // member templates; removing the body would remove that instantiation.
  bool VisitMemberExpr(MemberExpr* e) {
    if (e->isTypeDependent() || e->isValueDependent()) return true;
    const auto* d = e->getMemberDecl();
    if (const auto* f = dyn_cast<FunctionDecl>(d)) {
      if (f->getTemplateSpecializationArgs() || f->getInstantiatedFromMemberFunction()) blocked = true;
    } else if (const auto* v = dyn_cast<VarDecl>(d)) {
      if (v->getInstantiatedFromStaticDataMember() || isa<VarTemplateSpecializationDecl>(v)) blocked = true;
    }
    if (const auto* owner = dyn_cast<CXXRecordDecl>(d->getDeclContext()); owner && (isa<ClassTemplateSpecializationDecl>(owner) || owner->getInstantiatedFromMemberClass()))
      blocked = true;
    return true;
  }
  bool VisitConceptSpecializationExpr(ConceptSpecializationExpr* e) {
    if (!e->isValueDependent()) blocked = true;
    return true;
  }
  bool VisitTypeLoc(TypeLoc l) {
    if (!l.getType()->isDependentType() && (l.getType()->getAs<TemplateSpecializationType>() ||
        isa_and_nonnull<ClassTemplateSpecializationDecl>(l.getType()->getAsCXXRecordDecl()))) blocked = true;
    return true;
  }
};
void decideBodies(Analysis& a, const Bodies& found) {
  for (const auto* f : found.candidates) {
    UninstantiatedBody result;
    result.entityName = f->getQualifiedNameAsString();
    const auto* body = f->getBody();
    const auto range = a.range(body->getSourceRange());
    std::string reason;
    if (range) {
      result.bodies.push_back(*range);
      // In a constructor function-try-block, the initializer remains. The
      // try token and the compound-statement plus handlers are separate spans.
      if (const auto* t = dyn_cast<CXXTryStmt>(body); t && isa<CXXConstructorDecl>(f)) {
        const auto keyword = a.range(SourceRange(t->getTryLoc()));
        const auto block = a.range(SourceRange(t->getTryBlock()->getBeginLoc(),t->getEndLoc()));
        if (keyword && block) result.bodies = {*keyword,*block};
        else reason = "body range unavailable";
      }
    } else reason = "body range unavailable";
    for (auto r : result.bodies) result.byteCount += r.end-r.begin;
    const auto line = a.sm.getSpellingLineNumber(a.sm.getExpansionLoc(body->getBeginLoc()));
    if (line && line <= a.model.lineMap.size()) result.original = a.model.lineMap[line-1];
    const auto* key = bodyPattern(f);
    if (reason.empty() && found.specialized.contains(key)) reason = "explicit specialization or instantiation";
    if (reason.empty() && found.instantiated.contains(key)) reason = "instantiated definition";
    if (reason.empty()) {
      // Match D3g's first-discovery ordering across the function and every
      // enclosing template, rather than declaration-pointer ordering.
      std::set<const Decl*> contexts{pattern(f)};
      for (auto* d = f->getDeclContext(); d; d = d->getParent())
        if (const auto* declaration = dyn_cast<Decl>(d)) contexts.insert(pattern(declaration));
      for (auto node : a.systemOrder) if (!node.specification && contexts.contains(node.decl)) {
        reason = a.systemReason(node); break;
      }
    }
    if (reason.empty() && f->getReturnType()->getContainedAutoType()) reason = "deduced return type";
    if (reason.empty()) if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && m->isVirtual()) reason = "virtual member";
    if (reason.empty() && isa<CoroutineBodyStmt>(body)) reason = "coroutine";
    for (auto* d = f->getDeclContext(); d && reason.empty(); d = d->getParent())
      if (const auto* r = dyn_cast<CXXRecordDecl>(d); r && found.explicitClasses.contains(constructorPattern(r)))
        reason = "enclosing class explicit specialization or instantiation";
    if (reason.empty() && (f->isConstexpr() || f->isConsteval()) && a.model.uninstantiatedBodiesJudgeCplusplus < 202302)
      reason = "constexpr before C++23 judge dialect";
    if (reason.empty() && (a.macro(body->getSourceRange()) ||
        std::any_of(result.bodies.begin(),result.bodies.end(),[&](auto r) { return a.crosses(r); })))
      reason = "macro or source directive";
    if (reason.empty() && !a.model.assumeInstantiationEffects) {
      BodyEffects effects; effects.TraverseStmt(const_cast<Stmt*>(body));
      if (effects.blocked) reason = "instantiation-effects disabled";
    }
    if (reason.empty() && a.model.discardedArmsGate != "applied") reason = "gate";
    result.wouldStub = reason.empty();
    if (result.wouldStub && !a.released.empty()) {
      result.requirementBounded = a.released.contains(Node{pattern(f)});
      for (auto* d = f->getDeclContext(); d; d = d->getParent())
        if (const auto* declaration = dyn_cast<Decl>(d)) result.requirementBounded |= a.released.contains(Node{pattern(declaration)});
    }
    result.reason = reason.empty() ? "never instantiated" : reason;
    a.model.uninstantiatedBodies.push_back(std::move(result));
  }
  std::sort(a.model.uninstantiatedBodies.begin(),a.model.uninstantiatedBodies.end(),[](const auto& x,const auto& y) {
    return (x.bodies.empty() ? 0 : x.bodies.front().begin) < (y.bodies.empty() ? 0 : y.bodies.front().begin);
  });
}

// Policy D3j (§4.7 "Arity-dead deduction guides"): written user deduction
// guides, patterns only (instantiated member guides share their identity).
class Guides final : public RecursiveASTVisitor<Guides> {
  Analysis& a;
public:
  std::vector<const CXXDeductionGuideDecl*> written;
  explicit Guides(Analysis& analysis) : a(analysis) {}
  bool VisitCXXDeductionGuideDecl(CXXDeductionGuideDecl* d) {
    if (d->isImplicit() || !a.user(d->getLocation()) || a.sm.isInSystemHeader(d->getLocation()) ||
        d->getTemplateInstantiationPattern() || d->getPrimaryTemplate()) return true;
    if (const auto* t = d->getDescribedFunctionTemplate(); t && t->getInstantiatedFromMemberTemplate()) return true;
    if (std::find(written.begin(),written.end(),d) == written.end()) written.push_back(d);
    return true;
  }
};
class GuideLambdas final : public RecursiveASTVisitor<GuideLambdas> {
public:
  bool found = false;
  bool VisitLambdaExpr(LambdaExpr*) { found = true; return true; }
};
// What system code can reach under widened A6 (§1.3), conservative by
// construction: starting from what is passed to system code (R, its
// ADL-associated classes, arguments of system templates, template-template
// arguments, S1/S2 seeds), every user declaration, type and template that a
// reachable declaration references anywhere is reachable too, to a fixpoint.
// A reachable declaration is traversed whole: template parameter lists and
// defaults, constraints, bases, members, member function bodies (patterns,
// also uninstantiated, whatever the return type), default arguments and
// member initializers, exception specifications, friends and nested classes.
// A reachable class template also exposes all its partial and explicit
// specializations. Dependent names resolve to every user declaration with
// that name. Anything that cannot be resolved quarantines every guide.
// (Codex review of 20793f2: template defaults, unused partial
// specializations and callback bodies.)
struct GuideReach {
  Analysis& a;
  std::set<const CXXRecordDecl*> templates, classes;
  std::set<const Decl*> seen;
  std::vector<const Decl*> work;
  std::set<const Type*> types;
  std::map<std::string,std::vector<const NamedDecl*>> names;
  std::set<std::string> namesSeen;
  std::string unresolved;
  // Every user partial or explicit specialization (class, function,
  // variable, member) by the declaration it specializes. Reaching or
  // traversing that declaration schedules them all: normalizing to a
  // pattern only adds declarations, never replaces them (Codex round 2).
  std::map<const Decl*,std::vector<const Decl*>> specializations;
  explicit GuideReach(Analysis& analysis) : a(analysis) {}
  static const Decl* origin(const Decl* d) {
    if (const auto* t = dyn_cast<RedeclarableTemplateDecl>(d)) {
      while (const auto* from = t->getInstantiatedFromMemberTemplate()) t = from;
      return t->getTemplatedDecl()->getCanonicalDecl();
    }
    return d->getCanonicalDecl();
  }
  void related(const Decl* d) {
    if (!d) return;
    const auto it = specializations.find(origin(d));
    if (it == specializations.end()) return;
    for (const auto* spec : it->second) specialization(spec);
  }
  void specialization(const Decl* spec) {
    if (const auto* f = dyn_cast<FunctionDecl>(spec)) { for (const auto* redecl : f->redecls()) schedule(redecl); return; }
    if (const auto* v = dyn_cast<VarDecl>(spec)) { for (const auto* redecl : v->redecls()) schedule(redecl); return; }
    if (const auto* r = dyn_cast<CXXRecordDecl>(spec)) {
      classes.insert(constructorPattern(r));
      schedule(r->getDefinition() ? r->getDefinition() : r);
      return;
    }
    schedule(spec);
  }
  static bool explicitSpecialization(const Decl* d) {
    if (const auto* f = dyn_cast<FunctionDecl>(d)) return f->getTemplateSpecializationKind() == TSK_ExplicitSpecialization;
    if (const auto* v = dyn_cast<VarDecl>(d)) return v->getTemplateSpecializationKind() == TSK_ExplicitSpecialization || isa<VarTemplatePartialSpecializationDecl>(v);
    if (const auto* r = dyn_cast<CXXRecordDecl>(d)) return r->getTemplateSpecializationKind() == TSK_ExplicitSpecialization || isa<ClassTemplatePartialSpecializationDecl>(r);
    return false;
  }
  void fail(std::string why) { if (unresolved.empty()) unresolved = std::move(why); }
  // The traversal model (Codex round 4): a reached declaration brings every
  // redeclaration (each with its own template head, defaults, constraints,
  // specifiers and initializer), its described template's redeclarations,
  // and, when nested in a function, that function and its specializations.
  // Templates are traversed with all instantiations Clang formed.
  void schedule(const Decl* d) {
    if (!d || !a.user(d->getLocation())) return;
    if (seen.insert(d).second) work.push_back(d);
    expand(d);
  }
  std::set<const Decl*> expanded;
  void expand(const Decl* d) {
    if (!d || !expanded.insert(d).second) return;
    for (const auto* redecl : d->redecls()) if (redecl != d) schedule(redecl);
    const TemplateDecl* described = nullptr;
    if (const auto* f = dyn_cast<FunctionDecl>(d)) described = f->getDescribedFunctionTemplate();
    else if (const auto* v = dyn_cast<VarDecl>(d)) described = v->getDescribedVarTemplate();
    else if (const auto* r = dyn_cast<CXXRecordDecl>(d)) described = r->getDescribedClassTemplate();
    else if (const auto* alias = dyn_cast<TypeAliasDecl>(d)) described = alias->getDescribedAliasTemplate();
    if (described) templateDecl(described);
    if (const auto* t = dyn_cast<RedeclarableTemplateDecl>(d)) {
      for (const auto* redecl : t->redecls()) if (redecl != d) schedule(redecl);
      if (!isa<ClassTemplateDecl>(t)) schedule(t->getCanonicalDecl());
    }
    // A declaration nested in a function (local class, closure, static
    // local) is reached with the template arguments of every enclosing
    // function or class specialization (the instantiated nested declaration
    // carries them too and is traversed as well). The enclosing function's
    // body is not reachable through a nested type: system code can name
    // only its members, which are traversed.
    if (d->getParentFunctionOrMethod())
      for (const DeclContext* c = d->getDeclContext(); c && !c->isFileContext(); c = c->getParent()) {
        if (const auto* f = dyn_cast<FunctionDecl>(c)) {
          if (const auto* args = f->getTemplateSpecializationArgs()) for (const auto& arg : args->asArray()) argument(arg);
        } else if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(c))
          for (const auto& arg : spec->getTemplateArgs().asArray()) argument(arg);
      }
  }
  void record(const CXXRecordDecl* r) {
    if (!r) return;
    if (r->isInjectedClassName()) if (const auto* parent = dyn_cast<CXXRecordDecl>(r->getDeclContext())) r = parent;
    if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r)) {
      for (const auto& arg : spec->getTemplateArgs().asArray()) argument(arg);
      templateDecl(spec->getSpecializedTemplate());
      // Explicit specializations are their own spelling; instantiations are
      // covered by their pattern (a partial specialization or the primary).
      if (!spec->isExplicitSpecialization() && !isa<ClassTemplatePartialSpecializationDecl>(spec)) return;
    }
    if (!a.user(r->getLocation())) return;
    if (explicitSpecialization(r)) specialization(r);
    if (const auto* t = r->getDescribedClassTemplate()) { templateDecl(t); return; }
    const auto* p = cast<CXXRecordDecl>(pattern(r));
    classes.insert(constructorPattern(r));
    // Both the pattern and the concrete (instantiated local or member)
    // class: the latter carries the enclosing specialization's arguments.
    schedule(p ? p : r);
    if (p != r) schedule(r);
  }
  std::set<const Decl*> templatesExpanded;
  // traversed: the template is being traversed inline as a member.
  void templateDecl(const TemplateDecl* t, bool traversed = false) {
    if (!t) return;
    if (const auto* c = dyn_cast<ClassTemplateDecl>(t)) {
      while (const auto* from = c->getInstantiatedFromMemberTemplate()) c = from;
      if (!a.user(c->getLocation())) return;
      const auto* key = constructorPattern(c->getTemplatedDecl());
      templates.insert(key); classes.insert(key);
      if (!templatesExpanded.insert(c->getCanonicalDecl()).second) return;
      if (!traversed && seen.insert(c->getCanonicalDecl()).second) work.push_back(c->getCanonicalDecl());
      for (const auto* redecl : c->redecls()) expand(redecl);
      llvm::SmallVector<ClassTemplatePartialSpecializationDecl*,4> partials;
      const_cast<ClassTemplateDecl*>(c)->getPartialSpecializations(partials);
      for (const auto* partial : partials) { classes.insert(constructorPattern(partial)); schedule(partial); }
      for (const auto* spec : const_cast<ClassTemplateDecl*>(c)->specializations())
        if (spec->isExplicitSpecialization() || spec->isExplicitInstantiationOrSpecialization()) schedule(spec);
    } else if (isa<TemplateTemplateParmDecl>(t)) return;
    else if (const auto* f = dyn_cast<FunctionTemplateDecl>(t)) function(f->getTemplatedDecl());
    else {
      // Member alias/variable templates come with their class, and all
      // their own redeclarations (out-of-class heads) with themselves.
      if (const auto* parent = dyn_cast<CXXRecordDecl>(t->getDeclContext())) record(parent);
      schedule(t);
    }
  }
  void templateName(TemplateName n) {
    if (const auto* d = n.getAsTemplateDecl()) { templateDecl(d); return; }
    if (const auto* dependent = n.getAsDependentTemplateName()) {
      if (const auto* id = dependent->getName().getIdentifier()) name(id->getName().str());
      else fail("dependent template name without identifier");
      return;
    }
    if (n.getAsSubstTemplateTemplateParmPack() || n.getAsAssumedTemplateName()) return;
    if (const auto* overloaded = n.getAsOverloadedTemplate()) for (const auto* d : *overloaded) decl(d);
  }
  void argument(const TemplateArgument& arg) {
    switch (arg.getKind()) {
    case TemplateArgument::Type: type(arg.getAsType()); break;
    case TemplateArgument::Template: case TemplateArgument::TemplateExpansion:
      templateName(arg.getAsTemplateOrTemplatePattern()); break;
    case TemplateArgument::Pack: for (const auto& x : arg.pack_elements()) argument(x); break;
    case TemplateArgument::Declaration: decl(arg.getAsDecl()); type(arg.getAsDecl()->getType()); break;
    case TemplateArgument::StructuralValue: case TemplateArgument::NullPtr: type(arg.getNonTypeTemplateArgumentType()); break;
    default: break;
    }
  }
  void type(QualType t) {
    if (t.isNull() || !types.insert(t.getTypePtr()).second) return;
    if (t->isPointerType() || t->isReferenceType()) type(t->getPointeeType());
    if (const auto* array = a.ast.getAsArrayType(t)) type(array->getElementType());
    if (const auto* m = t->getAs<MemberPointerType>()) { record(m->getMostRecentCXXRecordDecl()); type(m->getPointeeType()); }
    if (const auto* f = t->getAs<FunctionProtoType>()) { type(f->getReturnType()); for (auto p : f->param_types()) type(p); }
    if (const auto* spec = t->getAs<TemplateSpecializationType>()) {
      templateName(spec->getTemplateName());
      for (const auto& arg : spec->template_arguments()) argument(arg);
    }
    if (const auto* deduced = t->getAs<DeducedTemplateSpecializationType>()) templateName(deduced->getTemplateName());
    if (const auto* dependent = t->getAs<DependentNameType>()) name(dependent->getIdentifier()->getName().str());
    if (const auto* typedefType = t->getAs<TypedefType>()) { decl(typedefType->getDecl()); type(typedefType->getDecl()->getUnderlyingType()); }
    if (const auto* e = t->getAs<EnumType>()) decl(e->getDecl());
    if (const auto* r = t->getAsCXXRecordDecl()) record(r);
    const auto canonical = a.ast.getCanonicalType(t);
    if (canonical != t) type(canonical);
  }
  // Every user declaration with this name (dependent and unresolved names).
  void name(const std::string& spelling) {
    if (!namesSeen.insert(spelling).second) return;
    if (const auto it = names.find(spelling); it != names.end()) for (const auto* d : it->second) decl(d);
  }
  void decl(const Decl* d) {
    if (!d) return;
    if (const auto* shadow = dyn_cast<UsingShadowDecl>(d)) d = shadow->getTargetDecl();
    if (const auto* t = dyn_cast<TemplateDecl>(d)) { templateDecl(t); return; }
    if (const auto* r = dyn_cast<CXXRecordDecl>(d)) { record(r); return; }
    if (const auto* f = dyn_cast<FunctionDecl>(d)) { function(f); return; }
    if (!a.user(d->getLocation())) return;
    if (isa<NamespaceDecl,NamespaceAliasDecl,LabelDecl,TemplateTypeParmDecl,NonTypeTemplateParmDecl>(d)) return;
    // Locals and parameters come with their function (and its specializations).
    // Locals and parameters: their types (the expressions using them are
    // traversed where they occur); the enclosing body is not nameable.
    if (d->getDeclContext()->isFunctionOrMethod()) {
      if (const auto* v = dyn_cast<ValueDecl>(d)) type(v->getType());
      return;
    }
    if (const auto* e = dyn_cast<EnumConstantDecl>(d)) { decl(cast<Decl>(e->getDeclContext())); return; }
    if (const auto* spec = dyn_cast<VarTemplateSpecializationDecl>(d)) {
      if (explicitSpecialization(spec)) specialization(spec); // its own type and initializer
      templateDecl(spec->getSpecializedTemplate());
      return;
    }
    if (const auto* v = dyn_cast<VarDecl>(d)) {
      if (explicitSpecialization(v)) specialization(v);
      if (const auto* from = v->getInstantiatedFromStaticDataMember()) v = from;
      if (const auto* definition = v->getDefinition(); definition && definition->isOutOfLine()) schedule(definition);
      d = v;
    }
    // A member makes its whole class reachable.
    if (const auto* parent = dyn_cast<CXXRecordDecl>(d->getDeclContext())) { record(parent); return; }
    schedule(pattern(d) ? pattern(d) : d);
  }
  void function(const FunctionDecl* f) {
    if (!f) return;
    // An explicit specialization has its own signature and body.
    if (a.user(f->getLocation()) && explicitSpecialization(f)) specialization(f);
    if (const auto* t = f->getPrimaryTemplate()) templateDecl(t); // traversed with its instantiations
    if (a.user(f->getLocation()) && f->getTemplateInstantiationPattern()) schedule(f); // the instance itself
    if (f->getPrimaryTemplate()) return;
    if (const auto* p = f->getTemplateInstantiationPattern()) f = p;
    if (const auto* from = f->getInstantiatedFromMemberFunction()) f = from;
    if (!a.user(f->getLocation())) return;
    // A template's head (defaults, constraints) belongs to its template.
    const auto add = [&](const FunctionDecl* x) {
      if (const auto* t = x->getDescribedFunctionTemplate()) schedule(t); else schedule(x);
    };
    if (const auto* parent = dyn_cast<CXXRecordDecl>(f->getDeclContext())) {
      record(parent); // In-class declarations and bodies come with the class.
      for (const auto* redecl : f->redecls()) if (redecl->isOutOfLine()) add(redecl);
      return;
    }
    for (const auto* redecl : f->redecls()) add(redecl);
  }
  void run();
  std::string quarantine(const CXXRecordDecl* key) const {
    if (templates.contains(key) || classes.contains(key)) return "system-reachable class template";
    for (const auto* d = key->getDeclContext(); d; d = d->getParent())
      if (const auto* r = dyn_cast<CXXRecordDecl>(d)) {
        const auto* k = constructorPattern(r);
        if (templates.contains(k) || classes.contains(k)) return "member of a system-reachable class";
      }
    return {};
  }
};
// Traverses one reachable declaration whole: every pattern and every
// instantiation Clang formed of it.
class ReachTraversal final : public RecursiveASTVisitor<ReachTraversal> {
  GuideReach& r;
  const Decl* root;
public:
  ReachTraversal(GuideReach& reach, const Decl* d) : r(reach), root(d) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool shouldVisitLambdaBody() const { return true; }
  bool TraverseDecl(Decl* d) {
    if (!d) return true;
    // Separately scheduled out-of-line pieces keep their own traversal.
    if (d != root) {
      r.seen.insert(d); // traversed inline here, not again on its own
      if (const auto* f = dyn_cast<FunctionDecl>(d)) r.function(f);
      if (const auto* t = dyn_cast<FunctionTemplateDecl>(d)) r.function(t->getTemplatedDecl());
    }
    return RecursiveASTVisitor::TraverseDecl(d);
  }
  bool TraverseTemplateName(TemplateName n) { r.templateName(n); return RecursiveASTVisitor::TraverseTemplateName(n); }
  bool VisitTypeLoc(TypeLoc l) { r.type(l.getType()); return true; }
  bool VisitExpr(Expr* e) { r.type(e->getType()); return true; }
  bool VisitDeclRefExpr(DeclRefExpr* e) { r.decl(e->getDecl()); r.decl(e->getFoundDecl()); return true; }
  bool VisitMemberExpr(MemberExpr* e) { r.decl(e->getMemberDecl()); return true; }
  bool VisitOverloadExpr(OverloadExpr* e) {
    for (const auto* d : e->decls()) r.decl(d);
    r.name(e->getName().getAsString());
    return true;
  }
  bool VisitCXXDependentScopeMemberExpr(CXXDependentScopeMemberExpr* e) { r.name(e->getMember().getAsString()); return true; }
  bool VisitDependentScopeDeclRefExpr(DependentScopeDeclRefExpr* e) { r.name(e->getDeclName().getAsString()); return true; }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) { r.decl(e->getConstructor()); return true; }
  bool VisitCXXNewExpr(CXXNewExpr* e) { r.decl(e->getOperatorNew()); r.decl(e->getOperatorDelete()); return true; }
  bool VisitCXXDeleteExpr(CXXDeleteExpr* e) { r.decl(e->getOperatorDelete()); return true; }
  bool VisitLambdaExpr(LambdaExpr* e) { r.record(e->getLambdaClass()); return true; }
  bool VisitConceptSpecializationExpr(ConceptSpecializationExpr* e) { r.decl(e->getNamedConcept()); return true; }
  bool VisitDecl(Decl* d) {
    // Traversed here: mark it, then bring its other forms (redeclarations,
    // described template, enclosing function) and its specializations.
    if (!isa<TranslationUnitDecl,NamespaceDecl>(d)) { r.seen.insert(d); r.expand(d); }
    r.related(d);
    return true;
  }
  bool VisitUsingShadowDecl(UsingShadowDecl* d) { r.decl(d->getTargetDecl()); return true; }
  bool VisitUsingEnumDecl(UsingEnumDecl* d) { r.decl(d->getEnumDecl()); return true; }
  bool VisitUnresolvedUsingValueDecl(UnresolvedUsingValueDecl* d) { r.name(d->getDeclName().getAsString()); return true; }
  bool VisitUnresolvedUsingTypenameDecl(UnresolvedUsingTypenameDecl* d) { r.name(d->getDeclName().getAsString()); return true; }
  bool VisitFriendDecl(FriendDecl* d) {
    if (const auto* f = d->getFriendDecl()) r.decl(f);
    if (const auto* t = d->getFriendType()) r.type(t->getType());
    return true;
  }
  bool VisitCXXRecordDecl(CXXRecordDecl* d) {
    if (d != root && !d->isInjectedClassName() && !d->getDescribedClassTemplate()) {
      // Nested classes defined here are traversed inline; others separately.
      r.classes.insert(constructorPattern(d));
      if (d->isThisDeclarationADefinition()) r.seen.insert(d->getCanonicalDecl());
      else r.record(d);
    }
    if (d->hasDefinition() && d == d->getDefinition()) for (const auto& base : d->bases()) r.type(base.getType());
    return true;
  }
  bool VisitClassTemplateDecl(ClassTemplateDecl* d) {
    if (d != root) r.templateDecl(d,d->getTemplatedDecl()->isThisDeclarationADefinition());
    return true;
  }
};
void GuideReach::run() {
  for (std::size_t next = 0; next < work.size(); ++next) {
    const auto* d = work[next];
    if (const auto* c = dyn_cast<ClassTemplateDecl>(d)) {
      // Every template head (defaults may sit on any) and the definition.
      for (const auto* redecl : c->redecls())
        ReachTraversal(*this,redecl).TraverseDecl(const_cast<RedeclarableTemplateDecl*>(static_cast<const RedeclarableTemplateDecl*>(redecl)));
      continue;
    }
    if (const auto* r = dyn_cast<CXXRecordDecl>(d)) {
      if (const auto* definition = r->getDefinition()) d = definition;
    }
    ReachTraversal(*this,d).TraverseDecl(const_cast<Decl*>(d));
  }
}
// Widened A6: every argument of a system template specialization or
// concept-id (class, function, variable, alias; deduced or written) is
// passed to system code, whether or not the parse's library uses it, and so
// is every argument of a call or construction that system code (or an
// unresolved callee) receives. No trait is exempt: unlike R for D3g, D3j has
// no tripwire, so category-only traits (is_same) are treated like any other.
class SystemArguments final : public RecursiveASTVisitor<SystemArguments> {
  Analysis& a;
  GuideReach& reach;
  bool system(const Decl* t) const { return t && !a.user(t->getLocation()); }
  void arguments(llvm::ArrayRef<TemplateArgument> args) { for (const auto& arg : args) reach.argument(arg); }
public:
  SystemArguments(Analysis& analysis, GuideReach& r) : a(analysis), reach(r) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitFunctionDecl(FunctionDecl* f) {
    if (const auto* args = f->getTemplateSpecializationArgs(); args && system(f->getPrimaryTemplate())) arguments(args->asArray());
    return true;
  }
  bool VisitClassTemplateSpecializationDecl(ClassTemplateSpecializationDecl* d) {
    if (system(d->getSpecializedTemplate())) arguments(d->getTemplateArgs().asArray());
    return true;
  }
  bool VisitVarTemplateSpecializationDecl(VarTemplateSpecializationDecl* d) {
    if (system(d->getSpecializedTemplate())) arguments(d->getTemplateArgs().asArray());
    return true;
  }
  bool VisitTemplateSpecializationType(TemplateSpecializationType* t) {
    if (system(t->getTemplateName().getAsTemplateDecl())) arguments(t->template_arguments());
    return true;
  }
  bool VisitTemplateSpecializationTypeLoc(TemplateSpecializationTypeLoc l) { return VisitTemplateSpecializationType(const_cast<TemplateSpecializationType*>(l.getTypePtr())); }
  bool VisitConceptSpecializationExpr(ConceptSpecializationExpr* e) {
    if (system(e->getNamedConcept())) arguments(e->getTemplateArguments());
    return true;
  }
  bool VisitDeclRefExpr(DeclRefExpr* e) {
    // Explicit arguments of a system function template reference, also in
    // dependent code where no specialization exists yet.
    if (e->hasExplicitTemplateArgs() && system(e->getDecl()))
      for (const auto& arg : e->template_arguments()) reach.argument(arg.getArgument());
    return true;
  }
  bool VisitCallExpr(CallExpr* e) {
    // Arguments reach system code through a system callee, and possibly
    // through any callee that is not a resolved user function: a dependent
    // or overloaded name, a function pointer or a callable parameter.
    const auto* f = e->getDirectCallee();
    bool systemCallee = !f || !a.user(f->getLocation()) || e->isTypeDependent();
    if (const auto* callee = e->getCallee() ? dyn_cast<UnresolvedLookupExpr>(e->getCallee()->IgnoreParenImpCasts()) : nullptr)
      for (const auto* d : callee->decls()) systemCallee |= !a.user(d->getLocation());
    if (systemCallee) {
      for (const auto* arg : e->arguments()) reach.type(arg->getType());
      if (const auto* callee = e->getCallee()) reach.type(callee->getType());
    }
    return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) {
    if (system(e->getConstructor())) for (const auto* arg : e->arguments()) reach.type(arg->getType());
    return true;
  }
  bool VisitCXXUnresolvedConstructExpr(CXXUnresolvedConstructExpr* e) {
    for (const auto* arg : e->arguments()) reach.type(arg->getType());
    return true;
  }
  bool VisitUnresolvedLookupExpr(UnresolvedLookupExpr* e) {
    if (!e->hasExplicitTemplateArgs()) return true;
    bool systemCandidate = false;
    for (const auto* d : e->decls()) systemCandidate |= !a.user(d->getLocation());
    if (systemCandidate) for (const auto& arg : e->template_arguments()) reach.argument(arg.getArgument());
    return true;
  }
};
// Every user partial or explicit specialization, wherever declared, keyed by
// the template, member function, static data member or member class it
// specializes (following member-template instantiation back to the pattern).
class GuideSpecializations final : public RecursiveASTVisitor<GuideSpecializations> {
  Analysis& a;
  GuideReach& reach;
  void add(const Decl* key, const Decl* spec) {
    if (!key) return;
    auto& list = reach.specializations[GuideReach::origin(key)];
    if (std::find(list.begin(),list.end(),spec) == list.end()) list.push_back(spec);
  }
  // A specialization of a system template or system member (std::hash,
  // tuple_element, formatter, iterator_traits, ...) is selected by system
  // customization lookup: it is a root (Codex round 3).
  void systemOrigin(const Decl* key, const Decl* spec) {
    if (key && !a.user(key->getLocation())) roots.push_back(spec);
  }
  bool systemNamespace(const DeclContext* context) const {
    for (; context; context = context->getParent())
      if (const auto* ns = dyn_cast<NamespaceDecl>(context))
        for (const auto* redecl : ns->redecls()) if (!a.user(redecl->getLocation())) return true;
    return false;
  }
public:
  std::vector<const Decl*> roots;
  GuideSpecializations(Analysis& analysis, GuideReach& r) : a(analysis), reach(r) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool VisitDecl(Decl* d) {
    // Any user declaration placed in std or another system namespace.
    if (a.user(d->getLocation()) && !isa<NamespaceDecl>(d) && !d->getDeclContext()->isFunctionOrMethod() &&
        (systemNamespace(d->getDeclContext()) || systemNamespace(d->getLexicalDeclContext())))
      roots.push_back(d);
    return true;
  }
  bool VisitFunctionDecl(FunctionDecl* f) {
    if (!a.user(f->getLocation()) || !GuideReach::explicitSpecialization(f)) return true;
    if (const auto* t = f->getPrimaryTemplate()) { add(t,f); systemOrigin(t,f); }
    if (const auto* from = f->getInstantiatedFromMemberFunction()) { add(from,f); systemOrigin(from,f); }
    return true;
  }
  bool VisitVarDecl(VarDecl* v) {
    if (!a.user(v->getLocation()) || !GuideReach::explicitSpecialization(v)) return true;
    if (const auto* spec = dyn_cast<VarTemplateSpecializationDecl>(v)) { add(spec->getSpecializedTemplate(),v); systemOrigin(spec->getSpecializedTemplate(),v); }
    if (const auto* from = v->getInstantiatedFromStaticDataMember()) { add(from,v); systemOrigin(from,v); }
    return true;
  }
  bool VisitCXXRecordDecl(CXXRecordDecl* r) {
    if (!a.user(r->getLocation()) || !GuideReach::explicitSpecialization(r)) return true;
    if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r)) { add(spec->getSpecializedTemplate(),r); systemOrigin(spec->getSpecializedTemplate(),r); }
    if (const auto* from = r->getInstantiatedFromMemberClass()) { add(from,r); systemOrigin(from,r); }
    return true;
  }
  // A reachable class template brings its user deduction guides (template
  // heads, defaults, constraints, signature and return type; Codex round 3).
  bool VisitCXXDeductionGuideDecl(CXXDeductionGuideDecl* g) {
    if (!a.user(g->getLocation()) || g->isImplicit() || g->getTemplateInstantiationPattern()) return true;
    const Decl* written = g->getDescribedFunctionTemplate() ? static_cast<const Decl*>(g->getDescribedFunctionTemplate()) : g;
    add(g->getDeducedTemplate(),written);
    return true;
  }
};
// User declarations by name, for dependent names in reachable code.
class GuideNames final : public RecursiveASTVisitor<GuideNames> {
  Analysis& a;
  std::map<std::string,std::vector<const NamedDecl*>>& names;
public:
  GuideNames(Analysis& analysis, std::map<std::string,std::vector<const NamedDecl*>>& n) : a(analysis), names(n) {}
  bool VisitNamedDecl(NamedDecl* d) {
    if (a.user(d->getLocation()) && !d->getDeclName().isEmpty() && !d->getDeclContext()->isFunctionOrMethod())
      names[d->getDeclName().getAsString()].push_back(d);
    return true;
  }
};
// [over.match.class.deduct]: the aggregate deduction candidate exists only
// while the class has no user deduction guide. A user-declared or inherited
// constructor in the primary definition excludes aggregates (C++20), and
// constructors are never removed below the D3h survivor rule.
bool possiblyAggregate(const ClassTemplateDecl* c) {
  const auto* definition = c->getTemplatedDecl()->getDefinition();
  if (!definition) return true;
  for (const auto* d : definition->decls()) {
    if (const auto* ctor = dyn_cast<CXXConstructorDecl>(d); ctor && !ctor->isImplicit()) return false;
    if (const auto* t = dyn_cast<FunctionTemplateDecl>(d); t && isa<CXXConstructorDecl>(t->getTemplatedDecl())) return false;
    if (const auto* u = dyn_cast<UsingDecl>(d); u && u->getDeclName().getNameKind() == DeclarationName::CXXConstructorName) return false;
    if (const auto* u = dyn_cast<UnresolvedUsingValueDecl>(d); u && u->getDeclName().getNameKind() == DeclarationName::CXXConstructorName) return false;
  }
  return true;
}
void decideGuides(Analysis& a, const Constructors& found, const GuideReach& reach, const std::vector<const CXXDeductionGuideDecl*>& guides) {
  const auto name = [&](const NamedDecl* d) {
    std::string text;
    llvm::raw_string_ostream out(text);
    d->getNameForDiagnostic(out,a.ast.getPrintingPolicy(),true);
    return text;
  };
  for (const auto* g : guides) {
    ArityDeadGuide result;
    const auto* target = dyn_cast_or_null<ClassTemplateDecl>(g->getDeducedTemplate());
    result.className = target ? name(target) : g->getDeclName().getAsString();
    const Decl* declaration = g->getDescribedFunctionTemplate() ? static_cast<const Decl*>(g->getDescribedFunctionTemplate()) : g;
    std::string reason;
    if (a.macro(declaration->getSourceRange())) reason = "macro or source directive";
    auto range = a.range(declaration->getSourceRange());
    if (!reason.empty()) {
      if (range) result.declarations.push_back(*range);
    } else if (range) {
      const auto next = Lexer::findNextToken(declaration->getEndLoc(),a.sm,a.ast.getLangOpts());
      if (next && next->is(tok::semi) && a.user(next->getLocation()) && !next->getLocation().isMacroID())
        range->end = a.offset(next->getLocation())+1;
      else reason = "guide range unavailable";
      result.declarations.push_back(*range);
    } else reason = "guide range unavailable";
    const auto line = a.sm.getSpellingLineNumber(a.sm.getExpansionLoc(declaration->getBeginLoc()));
    if (line && line <= a.model.lineMap.size()) result.original = a.model.lineMap[line-1];
    if (reason.empty() && a.crosses(*range)) reason = "macro or source directive";
    if (reason.empty()) {
      GuideLambdas lambdas; lambdas.TraverseDecl(const_cast<Decl*>(declaration));
      if (lambdas.found) reason = "lambda-expression";
    }
    if (reason.empty() && !a.model.assumeInstantiationEffects) {
      BodyEffects effects; effects.TraverseDecl(const_cast<Decl*>(declaration));
      if (effects.blocked || !g->getDescribedFunctionTemplate()) reason = "instantiation-effects disabled";
    }
    if (reason.empty() && !target) reason = "deduced template unknown";
    if (reason.empty() && found.unknownDeduction) reason = "class template argument deduction: unresolved target";
    if (reason.empty() && found.unknownInheritingConstructors) reason = "inheriting constructors: unresolved";
    if (reason.empty() && !reach.unresolved.empty()) reason = "system reachability unresolved: " + reach.unresolved;
    if (reason.empty() && possiblyAggregate(target)) reason = "aggregate deduction possible";
    // Classes whose CTAD can draw on these guides: the template itself (and
    // its alias templates, which the attempt accounting resolves) and every
    // class inheriting its constructors, transitively (P2582 forms the
    // derived class's guides from the base's guides, same parameters).
    const auto* key = target ? constructorPattern(target->getTemplatedDecl()) : nullptr;
    std::vector<const CXXRecordDecl*> targets;
    if (reason.empty()) targets.push_back(key);
    for (std::size_t i = 0; i < targets.size(); ++i)
      for (const auto& edge : found.inheriting) if (constructorPattern(edge.base) == targets[i]) {
        const auto* derived = constructorPattern(edge.derived);
        if (std::find(targets.begin(),targets.end(),derived) == targets.end()) targets.push_back(derived);
      }
    const auto on = [&](const CXXRecordDecl* t) { return t == key ? std::string() : " (CTAD on " + name(t) + ")"; };
    for (const auto* t : targets) {
      if (!reason.empty()) break;
      if (const auto why = reach.quarantine(t); !why.empty()) reason = why + on(t);
      else if (found.unresolvedConstructors.contains(t)) reason = "inheriting constructors: unresolved" + on(t);
    }
    const auto accepted = arity(g);
    bool attempted = false;
    for (const auto* t : targets) {
      if (!reason.empty()) break;
      const auto it = found.deduction.find(t);
      if (it == found.deduction.end()) continue;
      attempted = true;
      if (it->second.unknown) { reason = "class template argument deduction: unknown arity" + on(t); break; }
      for (const auto n : it->second.arities)
        if (accepted.accepts(n)) { reason = "class template argument deduction: arity " + std::to_string(n) + on(t); break; }
    }
    result.wouldRemove = reason.empty();
    result.reason = reason.empty() ? (attempted ? "arity-dead" : "arity-dead: no CTAD attempt") : reason;
    a.model.arityDeadGuides.push_back(std::move(result));
  }
  std::stable_sort(a.model.arityDeadGuides.begin(),a.model.arityDeadGuides.end(),[](const auto& x,const auto& y) {
    return (x.declarations.empty() ? 0 : x.declarations.front().begin) < (y.declarations.empty() ? 0 : y.declarations.front().begin);
  });
}

// A20 needs a registry for the dialect; without one every seed stays.
bool requirementBounded(const PruningModel& model) {
  return model.assumeRequirementBoundedOperations && embeddedLibraryOperations().supports(model.dialect);
}
} // namespace
void analyzeUninstantiatedBodies(PruningModel& model, clang::CompilerInstance& compiler, const std::vector<EditRange>& macros) {
  model.uninstantiatedBodies.clear();
  if (!model.assumeUninstantiatedBodies) return;
  Analysis analysis(model,compiler,macros);
  analysis.tracing = false;
  analysis.bounded = requirementBounded(model);
  Bodies bodies(analysis);
  bodies.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  if (bodies.candidates.empty()) return;
  SystemEvaluations evaluations(analysis);
  evaluations.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  evaluations.finish();
  ConstexprArms visitor(analysis,evaluations);
  visitor.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  visitor.resolveDependentReferences(); visitor.finishCtad();
  analysis.closeRecords();
  if (analysis.bounded) boundOperations(analysis,evaluations);
  closeSystem(analysis);
  decideBodies(analysis,bodies);
}
void analyzeConstrainedConstructors(PruningModel& model, clang::CompilerInstance& compiler, clang::Sema& sema, const std::vector<EditRange>& macros) {
  model.constrainedConstructors.clear();
  if (!model.assumeConstrainedOutMembers) return;
  Analysis analysis(model,compiler,macros);
  analysis.tracing = false; analysis.constrainedAnalysis = true;
  Constructors constructors(analysis);
  constructors.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  constructors.finishDeductionTargets();
  if (constructors.candidates.empty()) return;
  const auto targetEqual = model.discardedArmsTargetEqual;
  model.discardedArmsTargetEqual = discardedArmsTargetEqual(model,compiler.getPreprocessor().getPredefines());
  SystemEvaluations evaluations(analysis);
  evaluations.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  evaluations.finish();
  ConstexprArms visitor(analysis,evaluations);
  visitor.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  visitor.resolveDependentReferences(); visitor.finishCtad();
  analysis.closeRecords(); closeSystem(analysis);
  decideConstructors(analysis,sema,constructors);
  model.discardedArmsTargetEqual = targetEqual;
}
void analyzeArityDeadGuides(PruningModel& model, clang::CompilerInstance& compiler, const std::vector<EditRange>& macros) {
  model.arityDeadGuides.clear();
  if (!model.assumeArityDeadGuides) return;
  Analysis analysis(model,compiler,macros);
  analysis.tracing = false;
  auto* tu = compiler.getASTContext().getTranslationUnitDecl();
  Guides guides(analysis);
  guides.TraverseDecl(tu);
  if (guides.written.empty()) return;
  // Every CTAD attempt and placeholder in the TU, shared with D3h (§4.7
  // conditions 4/5): uninstantiated, discarded and unevaluated code included.
  Constructors found(analysis);
  found.TraverseDecl(tu);
  found.finishDeductionTargets();
  // R, its ADL-associated classes and the direct system seeds (S3), before
  // closeSystem extends the seeds along user reference edges.
  SystemEvaluations evaluations(analysis);
  evaluations.TraverseDecl(tu);
  evaluations.finish();
  ConstexprArms visitor(analysis,evaluations);
  visitor.TraverseDecl(tu);
  visitor.resolveDependentReferences(); visitor.finishCtad();
  analysis.closeRecords();
  GuideReach reach(analysis);
  for (const auto* r : analysis.recordOrder) reach.record(r);
  for (const auto* r : analysis.associatedOrder) reach.record(r);
  for (const auto& node : analysis.systemOrder) {
    if (const auto* r = dyn_cast<CXXRecordDecl>(node.decl)) {
      if (r->getDescribedClassTemplate() || isa<ClassTemplatePartialSpecializationDecl>(r)) reach.templates.insert(constructorPattern(r));
      reach.record(r);
    } else if (const auto* named = dyn_cast<TypeAliasDecl>(node.decl)) {
      if (const auto* t = named->getDescribedAliasTemplate()) reach.templateDecl(t);
    } else reach.decl(node.decl); // S1/S2 members, initializers and ADL hooks
  }
  GuideNames index(analysis,reach.names);
  index.TraverseDecl(tu);
  GuideSpecializations specializations(analysis,reach);
  specializations.TraverseDecl(tu);
  for (const auto* root : specializations.roots) reach.decl(root);
  SystemArguments arguments(analysis,reach);
  arguments.TraverseDecl(tu);
  reach.run();
  decideGuides(analysis,found,reach,guides.written);
}
void analyzeConstexprArms(PruningModel& model, clang::CompilerInstance& compiler, const std::vector<EditRange>& macros) {
  // HandleTranslationUnit runs after Sema::ActOnEndOfTranslationUnit has
  // drained pending instantiations. Inspect that final AST without creating
  // instantiations as a side effect of certification.
  model.constexprArms.clear();
  model.discardedArmsTrace.clear();
  model.uninstantiatedBodies.clear();
  model.requirementBoundedClasses.clear();
  if (!model.assumeDiscardedArms) {
    analyzeUninstantiatedBodies(model,compiler,macros); return;
  }
  Analysis analysis{model,compiler,macros};
  analysis.bounded = requirementBounded(model);
  model.discardedArmsTargetEqual = discardedArmsTargetEqual(model,compiler.getPreprocessor().getPredefines());
  SystemEvaluations evaluations(analysis);
  evaluations.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  evaluations.finish();
  ConstexprArms visitor(analysis,evaluations);
  visitor.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  visitor.resolveDependentReferences(); visitor.finishCtad();
  analysis.closeRecords();
  if (analysis.bounded) boundOperations(analysis,evaluations);
  decide(analysis);
  // Reuse the closed D3g graph for D3i body decisions.
  if (model.assumeUninstantiatedBodies) {
    Bodies bodies(analysis);
    bodies.TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
    decideBodies(analysis,bodies);
  }
}
} // namespace distill
