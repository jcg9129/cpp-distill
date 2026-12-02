// SPDX-License-Identifier: GPL-3.0-or-later
#include "clang/constexpr_arms.h"
#include "core/names/portable_traits.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprConcepts.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/TypeLoc.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/Preprocessor.h"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace distill {
namespace {
using namespace clang;
const Decl* pattern(const Decl* d) {
  if (const auto* f = dyn_cast_or_null<FunctionDecl>(d)) {
    if (auto* p = f->getTemplateInstantiationPattern()) d = p;
  } else if (const auto* r = dyn_cast_or_null<CXXRecordDecl>(d)) {
    if (auto* p = r->getTemplateInstantiationPattern()) d = p;
  }
  return d ? d->getCanonicalDecl() : nullptr;
}
struct Instance {
  IfStmt* stmt;
  std::vector<const Decl*> contexts;
  int value = -1;
};
struct Site {
  std::vector<TemplateArgumentLoc> arguments;
  std::vector<const Expr*> deduced;
  std::vector<const Decl*> contexts;
};
struct Analysis {
  PruningModel& model;
  CompilerInstance& compiler;
  ASTContext& ast;
  SourceManager& sm;
  const std::vector<EditRange>& macros;
  std::map<std::size_t,std::vector<Instance>> groups;
  std::map<const Decl*,std::vector<Site>> sites;
  std::map<const Decl*,std::set<const Decl*>> edges;
  std::set<const Decl*> system;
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
  bool crosses(EditRange r) const {
    for (const auto& ranges : {macros,model.sourceDirectives})
      for (auto x : ranges) if (r.begin < x.end && x.begin < r.end) return true;
    return false;
  }
  void reference(const Decl* target, const std::vector<const Decl*>& contexts, bool fromSystem) {
    if (!target) return;
    for (auto* d = target; d; d = dyn_cast_or_null<Decl>(d->getDeclContext())) {
      if (!user(d->getLocation()) || !isa<FunctionDecl,CXXRecordDecl>(d)) continue;
      auto* key = pattern(d);
      if (fromSystem) system.insert(key);
      for (auto* source : contexts) if (source != target && isa<FunctionDecl,CXXRecordDecl>(source)) edges[pattern(source)].insert(key);
    }
  }
  void argumentSystem(const TemplateArgument& arg) {
    if (arg.getKind() == TemplateArgument::Type) {
      QualType t = arg.getAsType();
      while (t->isPointerType() || t->isReferenceType() || t->isArrayType()) {
        if (auto* a = ast.getAsArrayType(t)) t = a->getElementType(); else t = t->getPointeeType();
      }
      if (auto* r = t->getAsCXXRecordDecl()) {
        reference(r,{},true);
        if (const auto* s = dyn_cast<ClassTemplateSpecializationDecl>(r))
          for (const auto& a : s->getTemplateArgs().asArray()) argumentSystem(a);
      }
    } else if (arg.getKind() == TemplateArgument::Template || arg.getKind() == TemplateArgument::TemplateExpansion) {
      if (const auto* t = arg.getAsTemplateOrTemplatePattern().getAsTemplateDecl()) reference(t->getTemplatedDecl(),{},true);
    } else if (arg.getKind() == TemplateArgument::Declaration) reference(arg.getAsDecl(),{},true);
    else if (arg.getKind() == TemplateArgument::Pack) for (const auto& a : arg.pack_elements()) argumentSystem(a);
  }
};
// Walk the entire TU, including instantiated system bodies. POIs alone miss a
// specialization first instantiated by user code and subsequently used by a library.
class ConstexprArms final : public RecursiveASTVisitor<ConstexprArms> {
  Analysis& a;
  std::vector<const Decl*> contexts;
  std::set<const IfStmt*> seen;
  bool systemContext(clang::SourceLocation l) const {
    if (l.isValid() && !a.user(l)) return true;
    for (auto* d : contexts) if (isa<FunctionDecl>(d) && !a.user(d->getLocation())) return true;
    return false;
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
    if (call) for (auto* arg : call->arguments()) s.deduced.push_back(arg);
    a.sites[f->getCanonicalDecl()].push_back(std::move(s));
  }
public:
  explicit ConstexprArms(Analysis& x) : a(x) {}
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }
  bool TraverseDecl(Decl* d) {
    if (!d) return true;
    contexts.push_back(d);
    const bool ok = RecursiveASTVisitor::TraverseDecl(d);
    contexts.pop_back(); return ok;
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
    a.reference(e->getDecl(),contexts,systemContext(e->getExprLoc()));
    if (auto* f = dyn_cast<FunctionDecl>(e->getDecl()); f && e->hasExplicitTemplateArgs()) site(f,e);
    return true;
  }
  bool VisitMemberExpr(MemberExpr* e) {
    a.reference(e->getMemberDecl(),contexts,systemContext(e->getExprLoc())); return true;
  }
  bool VisitCallExpr(CallExpr* e) {
    auto* f = e->getDirectCallee();
    a.reference(f,contexts,systemContext(e->getExprLoc())); site(f,e->getCallee(),e); return true;
  }
  bool VisitCXXConstructExpr(CXXConstructExpr* e) {
    a.reference(e->getConstructor(),contexts,systemContext(e->getExprLoc())); return true;
  }
  bool VisitRecordTypeLoc(RecordTypeLoc l) {
    a.reference(l.getDecl(),contexts,systemContext(l.getBeginLoc())); return true;
  }
  bool VisitTemplateSpecializationTypeLoc(TemplateSpecializationTypeLoc l) {
    const auto* t = l.getTypePtr();
    auto* td = t->getTemplateName().getAsTemplateDecl();
    if (!td) return true;
    if (!a.user(td->getLocation())) for (const auto& arg : t->template_arguments()) a.argumentSystem(arg);
    if (const auto* r = t->getAsCXXRecordDecl()) {
      Site s; s.contexts = contexts;
      for (unsigned i = 0; i < l.getNumArgs(); ++i) s.arguments.push_back(l.getArgLoc(i));
      a.sites[r->getCanonicalDecl()].push_back(std::move(s));
    }
    return true;
  }
  bool VisitClassTemplateSpecializationDecl(ClassTemplateSpecializationDecl* d) {
    if (!a.user(d->getSpecializedTemplate()->getLocation()))
      for (const auto& arg : d->getTemplateArgs().asArray()) a.argumentSystem(arg);
    return true;
  }
};
struct Portable {
  Analysis& a;
  bool category = false, pure = false, categoryOnly = true;
  std::string reason;
  std::set<const Decl*> active, locals, parameters;
  std::set<const Decl*> provenanceActive, baseActive;
  explicit Portable(Analysis& x) : a(x) {}
  bool fail(std::string s) { if (reason.empty()) reason = "not portable: " + std::move(s); return false; }
  bool integer(QualType t) {
    if (t.isNull()) return fail("type");
    if (t->isDependentType()) return true;
    if (const auto* u = dyn_cast<UsingType>(t.getTypePtr())) return integer(u->desugar());
    if (const auto* alias = dyn_cast<TypedefType>(t.getTypePtr())) {
      const auto* decl = alias->getDecl(); const auto name = decl->getNameAsString();
      if (!a.user(decl->getLocation()) && !(a.model.discardedArmsTargetEqual &&
          (name == "size_t" || name == "ptrdiff_t" || name == "intmax_t" || name == "int64_t" || name == "uint64_t" || name == "int32_t")))
        return fail("library typedef " + name);
      if (a.user(decl->getLocation()) && (decl->getBeginLoc().isMacroID() || decl->getEndLoc().isMacroID())) return fail("macro");
      return integer(a.user(decl->getLocation()) ? decl->getUnderlyingType() : decl->getUnderlyingType().getCanonicalType());
    }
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
    case TemplateArgument::Type: return type(arg.getAsType());
    case TemplateArgument::Expression: return expr(arg.getAsExpr());
    case TemplateArgument::Integral: return arg.getIntegralType()->isEnumeralType() ? type(arg.getIntegralType()) : integer(arg.getIntegralType());
    case TemplateArgument::NullPtr: return true;
    case TemplateArgument::Pack:
      for (const auto& x : arg.pack_elements()) if (!argument(x)) return false;
      return true;
    default: return fail("template argument");
    }
  }
  bool sourceType(const TypeSourceInfo* info) {
    if (!info) return fail("type provenance unavailable");
    for (auto loc = info->getTypeLoc(); !loc.isNull(); loc = loc.getNextTypeLoc()) {
      if (loc.getBeginLoc().isMacroID() || loc.getEndLoc().isMacroID()) return fail("macro");
      if (const auto r = a.range(loc.getSourceRange()); r && a.crosses(*r)) return fail("macro");
      if (auto array = loc.getAs<ArrayTypeLoc>(); !array.isNull() && array.getSizeExpr() && !expr(array.getSizeExpr())) return false;
    }
    return type(info->getType());
  }
  bool written(const TemplateArgumentLoc& arg) {
    if (arg.getSourceRange().getBegin().isMacroID() || arg.getSourceRange().getEnd().isMacroID()) return fail("macro");
    if (auto r = a.range(arg.getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (arg.getArgument().getKind() == TemplateArgument::Type) {
      if (auto* info = arg.getTypeSourceInfo()) return sourceType(info);
      return fail("argument provenance");
    }
    if (arg.getArgument().getKind() == TemplateArgument::Expression) return expr(arg.getSourceExpression());
    if (arg.getArgument().getKind() == TemplateArgument::Integral) return expr(arg.getSourceIntegralExpression());
    if (arg.getArgument().getKind() == TemplateArgument::NullPtr) return expr(arg.getSourceNullPtrExpression());
    return fail("argument provenance unavailable");
  }
  const PortableTrait* registry(const NamedDecl* d) const {
    if (!d || a.user(d->getLocation())) return nullptr;
    const DeclContext* c = d->getDeclContext();
    while (c && !c->isTranslationUnit()) {
      const auto* n = dyn_cast<NamespaceDecl>(c);
      if (!n) return nullptr;
      if (n->getName() == "std")
        return embeddedPortableTraits().find(a.model.dialect,d->getNameAsString(),a.model.discardedArmsTargetEqual);
      if (!n->isInline()) return nullptr;
      c = c->getParent();
    }
    return nullptr;
  }
  bool traitSpelling(const NamedDecl* d, llvm::ArrayRef<TemplateArgumentLoc> args) {
    const auto* row = registry(d);
    if (!row) return fail("library trait " + d->getNameAsString());
    const bool saved = category; category = row->classifier == "category";
    bool ok = true;
    for (const auto& arg : args) if (!written(arg)) { ok = false; break; }
    category = saved; return ok;
  }
  bool trait(const NamedDecl* d, llvm::ArrayRef<TemplateArgument> args) {
    const auto* row = registry(d);
    if (!row) return fail("library trait " + d->getNameAsString());
    const bool saved = category;
    category = row->classifier == "category";
    bool ok = true;
    for (const auto& arg : args) if (!argument(arg)) { ok = false; break; }
    if (ok && row->classifier == "base") for (const auto& arg : args)
      if (arg.getKind() == TemplateArgument::Type) if (auto* record = arg.getAsType()->getAsCXXRecordDecl())
        if (!bases(record)) { ok = false; break; }
    category = saved; return ok;
  }
  bool bases(const CXXRecordDecl* record) {
    if (!a.user(record->getLocation())) return fail("library base");
    if (!baseActive.insert(record->getCanonicalDecl()).second) return fail("base cycle");
    bool ok = true;
    if (record->hasDefinition()) for (const auto& base : record->getDefinition()->bases()) {
      if (!type(base.getType())) { ok = false; break; }
      if (auto* parent = base.getType()->getAsCXXRecordDecl(); parent && !bases(parent)) { ok = false; break; }
    }
    baseActive.erase(record->getCanonicalDecl()); return ok;
  }
  bool sourceQualifier(NestedNameSpecifierLoc loc) {
    auto t = loc.getAsTypeLoc();
    if (t.isNull()) return true;
    if (auto spec = t.getAs<TemplateSpecializationTypeLoc>(); !spec.isNull()) {
      const auto* td = spec.getTypePtr()->getTemplateName().getAsTemplateDecl();
      const auto* row = registry(td);
      const bool saved = category; if (row) category = row->classifier == "category";
      bool ok = true;
      for (unsigned i = 0; i < spec.getNumArgs(); ++i) if (!written(spec.getArgLoc(i))) { ok = false; break; }
      category = saved; if (!ok) return false;
    }
    if (!type(t.getType())) return false;
    if (const auto* r = t.getType()->getAsCXXRecordDecl(); r && a.user(r->getLocation())) return bases(r);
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
    if (t.isNull()) return fail("type");
    const Type* raw = t.getTypePtr();
    if (const auto* p = dyn_cast<TemplateTypeParmType>(raw)) {
      if (p->getDecl()) parameters.insert(p->getDecl());
      categoryOnly &= category; return true;
    }
    if (const auto* usingType = dyn_cast<UsingType>(raw)) return type(usingType->desugar());
    if (const auto* alias = dyn_cast<TypedefType>(raw)) {
      const auto* decl = alias->getDecl();
      if (!a.user(decl->getLocation())) {
        const auto name = decl->getNameAsString();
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
      if (!active.insert(decl).second) return fail("type cycle");
      const bool ok = sourceType(decl->getTypeSourceInfo()); active.erase(decl); return ok;
    }
    if (const auto* spec = dyn_cast<TemplateSpecializationType>(raw)) {
      auto* td = spec->getTemplateName().getAsTemplateDecl();
      if (!td) return fail("dependent type");
      if (!a.user(td->getLocation())) return trait(td,spec->template_arguments());
      for (const auto& arg : spec->template_arguments()) if (!argument(arg)) return false;
      if (const auto* alias = dyn_cast<TypeAliasTemplateDecl>(td)) {
        if (!active.insert(alias).second) return fail("alias cycle");
        bool ok = true;
        for (const auto* p : *alias->getTemplateParameters()) {
          if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) ok = written(t->getDefaultArgument());
          if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) ok = written(n->getDefaultArgument());
          if (!ok) break;
        }
        ok = ok && sourceType(alias->getTemplatedDecl()->getTypeSourceInfo());
        active.erase(alias); return ok;
      }
      return true;
    }
    if (const auto* p = dyn_cast<SubstTemplateTypeParmType>(raw)) {
      parameters.insert(p->getReplacedParameter()); categoryOnly &= category;
      return type(p->getReplacementType());
    }
    if (const auto* p = dyn_cast<ParenType>(raw)) return type(p->getInnerType());
    if (const auto* b = dyn_cast<BuiltinType>(raw)) {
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
    if (const auto* e = dyn_cast<EnumType>(raw)) return a.user(e->getDecl()->getLocation()) || fail("library enum");
    if (const auto* r = dyn_cast<RecordType>(raw)) {
      if (!a.user(r->getDecl()->getLocation())) return fail("library type");
      if (const auto* spec = dyn_cast<ClassTemplateSpecializationDecl>(r->getDecl()))
        for (const auto& arg : spec->getTemplateArgs().asArray()) if (!argument(arg)) return false;
      return true;
    }
    return fail("type provenance");
  }
  bool function(const FunctionDecl* f, const CallExpr* call) {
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
    for (auto* p : f->parameters()) if (p->hasDefaultArg() || !integer(p->getType())) return fail("call parameter");
    if (!integer(f->getReturnType())) return false;
    if (primary) {
      for (auto* p : *primary->getTemplateParameters()) {
        if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) return fail("default template argument");
        if (const auto* t = dyn_cast<NonTypeTemplateParmDecl>(p); t && t->hasDefaultArgument()) return fail("default template argument");
      }
    }
    const Expr* callee = call->getCallee()->IgnoreParenImpCasts();
    if (call->usesADL()) for (const auto* arg : call->arguments())
      if (!arg->getType()->isIntegralOrEnumerationType() && !arg->getType()->isDependentType()) return fail("ADL call");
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
    if (!active.insert(body).second) return fail("constexpr call cycle");
    const auto savedLocals = locals; const bool savedPure = pure;
    pure = true;
    for (auto* p : body->parameters()) locals.insert(p);
    bool ok = stmt(body->getBody());
    locals = savedLocals; pure = savedPure; active.erase(body); return ok;
  }
  bool expr(const Expr* e) {
    if (!e) return fail("expression");
    if (e->getBeginLoc().isMacroID() || e->getEndLoc().isMacroID()) return fail("macro");
    if (auto r = a.range(e->getSourceRange()); r && a.crosses(*r)) return fail("macro");
    if (const auto* subst = dyn_cast<SubstNonTypeTemplateParmExpr>(e)) {
      parameters.insert(subst->getParameter());
      // Clang synthesizes an enum-typed IntegerLiteral for a substituted enum
      // argument. Its written value is certified at the instantiation sites.
      if (subst->getParameter()->getType()->isEnumeralType()) return type(subst->getParameter()->getType());
      return expr(subst->getReplacement());
    }
    if (const auto* c = dyn_cast<ConstantExpr>(e)) return expr(c->getSubExpr());
    if (const auto* p = dyn_cast<ParenExpr>(e)) return expr(p->getSubExpr());
    if (const auto* c = dyn_cast<CastExpr>(e)) {
      const auto kind = c->getCastKind();
      if (kind == CK_PointerToBoolean && c->getSubExpr()->getType()->isNullPtrType()) return expr(c->getSubExpr());
      if (kind != CK_NoOp && kind != CK_LValueToRValue && kind != CK_IntegralCast && kind != CK_IntegralToBoolean) return fail("conversion");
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
      if (isa<TypedefType>(t.getTypePtr()) && !type(t)) return false;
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
      if (integerLimit(decl)) return limitSpelling(d);
      if (!sourceQualifier(d->getQualifierLoc())) return false;
      if (decl->getName() == "value") {
        if (const auto qualifier = d->getQualifier(); qualifier && qualifier.getAsType()) {
          const auto* spec = dyn_cast<TemplateSpecializationType>(qualifier.getAsType());
          if (spec && registry(spec->getTemplateName().getAsTemplateDecl())) return type(QualType(spec,0));
        }
      }
      if (locals.contains(decl)) return true;
      if (isa<NonTypeTemplateParmDecl>(decl)) { parameters.insert(decl); return true; }
      if (const auto* item = dyn_cast<EnumConstantDecl>(decl)) {
        if (!a.user(item->getLocation())) return fail("library enumerator");
        const auto* owner = cast<EnumDecl>(item->getDeclContext());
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
      }
      if (const auto* v = dyn_cast<VarDecl>(decl)) {
        if (!a.user(v->getLocation()) || !v->isConstexpr() || !v->getInit()) return fail("variable");
        if (!active.insert(v).second) return fail("initializer cycle");
        const bool ok = expr(v->getInit()); active.erase(v); return ok;
      }
      return fail("reference");
    }
    if (const auto* conceptExpr = dyn_cast<ConceptSpecializationExpr>(e)) {
      const auto* decl = conceptExpr->getNamedConcept();
      const auto* spelling = conceptExpr->getTemplateArgsAsWritten();
      if (!a.user(decl->getLocation()))
        return (!spelling || traitSpelling(decl,spelling->arguments())) && trait(decl,conceptExpr->getTemplateArguments());
      if (spelling) for (const auto& arg : spelling->arguments()) if (!written(arg)) return false;
      for (const auto& arg : conceptExpr->getTemplateArguments()) if (!argument(arg)) return false;
      if (!active.insert(decl).second) return fail("concept cycle");
      const bool ok = expr(decl->getConstraintExpr()); active.erase(decl); return ok;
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
      return fail("dependent member access");
    }
    return fail(isa<RequiresExpr>(e) ? "requires-expression" : isa<LambdaExpr>(e) ? "lambda" : std::string("expression ") + e->getStmtClassName());
  }
  bool stmt(const Stmt* s) {
    if (!s) return true;
    if (const auto* e = dyn_cast<Expr>(s)) return expr(e);
    if (const auto* decls = dyn_cast<DeclStmt>(s)) {
      for (const auto* decl : decls->decls()) {
        const auto* v = dyn_cast<VarDecl>(decl);
        if (!v || v->isStaticLocal() || v->getTLSKind() != VarDecl::TLS_None) return fail("constexpr local");
        if (v->getType()->isReferenceType()) {
          const auto* ref = v->getInit() ? dyn_cast<DeclRefExpr>(v->getInit()->IgnoreParenImpCasts()) : nullptr;
          if (!ref || !locals.contains(ref->getDecl()) || !integer(v->getType()->getPointeeType())) return fail("nonlocal reference");
        } else if (!integer(v->getType())) return false;
        if (v->getInit() && !expr(v->getInit())) return false;
        locals.insert(v);
      }
      return true;
    }
    if (!isa<CompoundStmt,ReturnStmt,IfStmt,ForStmt,WhileStmt,DoStmt,SwitchStmt,CaseStmt,DefaultStmt,BreakStmt,ContinueStmt,NullStmt>(s)) return fail("constexpr statement");
    for (const auto* child : s->children()) if (!stmt(child)) return false;
    return true;
  }
  bool provenance(const Decl* d) {
    if (!d) return true;
    const TemplateParameterList* params = nullptr;
    if (const auto* f = dyn_cast<FunctionDecl>(d)) {
      if (const auto* p = f->getPrimaryTemplate()) params = p->getTemplateParameters();
    } else if (const auto* c = dyn_cast<ClassTemplateSpecializationDecl>(d)) params = c->getSpecializedTemplate()->getTemplateParameters();
    if (!params) return true;
    d = d->getCanonicalDecl();
    if (!provenanceActive.insert(d).second) return fail("argument provenance cycle");
    const auto found = a.sites.find(d);
    if (found == a.sites.end() || found->second.empty()) { provenanceActive.erase(d); return fail("argument provenance unavailable"); }
    bool ok = true;
    for (const auto& site : found->second) {
      for (const auto& arg : site.arguments) if (!written(arg)) { ok = false; break; }
      if (!ok) break;
      if (site.arguments.size() < params->size()) {
        if (!site.deduced.empty()) {
          for (const auto* arg : site.deduced) {
            const auto* ref = dyn_cast<DeclRefExpr>(arg->IgnoreParenImpCasts());
            const auto* var = ref ? dyn_cast<VarDecl>(ref->getDecl()) : nullptr;
            if (!(var && var->getTypeSourceInfo() ? sourceType(var->getTypeSourceInfo()) : type(arg->getType()))) { ok = false; break; }
          }
        } else {
          for (unsigned i = site.arguments.size(); i < params->size(); ++i) {
            const auto* p = params->getParam(i);
            if (const auto* t = dyn_cast<TemplateTypeParmDecl>(p); t && t->hasDefaultArgument()) ok = written(t->getDefaultArgument());
            else if (const auto* n = dyn_cast<NonTypeTemplateParmDecl>(p); n && n->hasDefaultArgument()) ok = written(n->getDefaultArgument());
            else { ok = fail("argument provenance unavailable"); }
            if (!ok) break;
          }
        }
      }
      if (!ok) break;
      for (const auto* enclosing : site.contexts) if (enclosing->getCanonicalDecl() != d && !provenance(enclosing)) { ok = false; break; }
      if (!ok) break;
    }
    provenanceActive.erase(d); return ok;
  }
};
class Vetoes final : public RecursiveASTVisitor<Vetoes> {
  Analysis& a;
  bool before23, nonDependent, nrvo;
public:
  std::string reason;
  Vetoes(Analysis& x, bool dependent, bool classReturn) : a(x), before23(!x.ast.getLangOpts().CPlusPlus23), nonDependent(!dependent), nrvo(classReturn) {}
  bool shouldVisitImplicitCode() const { return true; }
  bool VisitLambdaExpr(LambdaExpr*) { reason = "lambda-expression"; return true; }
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
bool targetEqual(Analysis& a) {
  if (!a.model.judgeProfile) return false;
  std::istringstream lines(a.compiler.getPreprocessor().getPredefines());
  std::string line, definitions;
  while (std::getline(lines,line)) if (line.starts_with("#define ")) definitions += line + '\n';
  const auto parse = parseMacros(definitions);
  if (!parse.ok()) return false;
  std::set<std::string,std::less<>> names = {
    "__SIZEOF_SHORT__", "__SIZEOF_INT__", "__SIZEOF_LONG__", "__SIZEOF_LONG_LONG__", "__SIZEOF_POINTER__",
    "__SIZEOF_SIZE_T__", "__SIZEOF_WCHAR_T__", "__SIZEOF_FLOAT__", "__SIZEOF_DOUBLE__", "__SIZEOF_LONG_DOUBLE__",
    "__CHAR_BIT__", "__SIZE_TYPE__", "__PTRDIFF_TYPE__", "__INTMAX_TYPE__", "__INT64_TYPE__", "__UINT64_TYPE__",
    "__INT32_TYPE__", "__WCHAR_TYPE__", "__CHAR16_TYPE__", "__CHAR32_TYPE__", "__CHAR_UNSIGNED__", "__SIZEOF_INT128__", "__BYTE_ORDER__"
  };
  for (const auto& [name,value] : parse.value()) { (void)value; if (name.starts_with("__LDBL_")) names.insert(name); }
  for (const auto& [name,value] : a.model.judgeInitial) { (void)value; if (name.starts_with("__LDBL_")) names.insert(name); }
  auto tokens = [](std::string_view s) {
    auto scan = scanDirectives(s); std::string result;
    if (scan.ok()) for (const auto& line : scan.value().lines) for (const auto& t : line.tokens) result += t.text + '\n';
    return result;
  };
  for (const auto& arg : a.model.parseArgv) if (arg.starts_with("-D") || arg.starts_with("-U")) {
    const auto name = arg.substr(2,arg.find('=') == arg.npos ? arg.npos : arg.find('=')-2);
    if (names.contains(name)) return false;
  }
  for (const auto& name : names) {
    const auto p = parse.value().find(name);
    const auto j = a.model.judgeInitial.find(name);
    if (j == a.model.judgeInitial.end()) return false;
    const auto& fact = j->second;
    if (std::find(fact.provenance.begin(),fact.provenance.end(),FactOrigin::commandOperation) != fact.provenance.end()) return false;
    if (p == parse.value().end()) { if (fact.state != MacroState::undefined) return false; }
    else if (fact.state != MacroState::known || !fact.definition || p->second.functionLike || fact.definition->functionLike ||
             tokens(p->second.replacement) != tokens(fact.definition->replacement)) return false;
  }
  return true;
}
void decide(Analysis& a) {
  bool changed;
  do {
    changed = false;
    for (const auto& [from,to] : a.edges) if (a.system.contains(from))
      for (const auto* target : to) changed |= a.system.insert(target).second;
  } while (changed);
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
      if (!isa<CompoundStmt>(arm)) {
        auto p = range->end;
        while (p < a.model.text.size() && (a.model.text[p] == ' ' || a.model.text[p] == '\t')) ++p;
        if (p < a.model.text.size() && a.model.text[p] == ';') range->end = p+1;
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
          if (a.system.contains(pattern(d))) reason = "system instantiation";
          if (const auto* f = dyn_cast<FunctionDecl>(d)) {
            if (isa_and_nonnull<CoroutineBodyStmt>(f->getBody())) reason = "coroutine";
            if (const auto* m = dyn_cast<CXXMethodDecl>(f); m && m->getParent()->isLambda() &&
                m->getParent()->getLambdaCaptureDefault() != LCD_None) reason = "capture-default lambda";
          }
        }
      }
      if (reason.empty() && s->getConditionVariable()) reason = "condition declaration";
      if (reason.empty() && (s->getIfLoc().isMacroID() || s->getCond()->getBeginLoc().isMacroID() || arm->getBeginLoc().isMacroID() ||
                             a.crosses(*condition) || a.crosses(*range))) reason = "macro";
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
        Portable portable{a};
        if (!portable.expr(s->getCond())) reason = portable.reason;
        else {
          for (const auto& i : instances) if (i.value >= 0 && !portable.expr(i.stmt->getCond())) { reason = portable.reason; break; }
        }
        if (reason.empty() && !portable.parameters.empty()) {
          portable.category = portable.categoryOnly;
          for (const auto& i : instances) if (i.value >= 0) {
            for (const auto* d : i.contexts) if (!portable.provenance(d)) { reason = portable.reason; break; }
            if (!reason.empty()) break;
          }
        }
      }
      if (reason.empty() && a.model.discardedArmsGate != "applied") reason = "gate";
      result.wouldRemove = reason.empty();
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
} // namespace
void analyzeConstexprArms(PruningModel& model, clang::CompilerInstance& compiler, const std::vector<EditRange>& macros) {
  model.constexprArms.clear();
  if (!model.assumeDiscardedArms) return;
  Analysis analysis{model,compiler,compiler.getASTContext(),compiler.getSourceManager(),macros,{},{},{},{}};
  model.discardedArmsTargetEqual = targetEqual(analysis);
  ConstexprArms(analysis).TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
  decide(analysis);
}
} // namespace distill
