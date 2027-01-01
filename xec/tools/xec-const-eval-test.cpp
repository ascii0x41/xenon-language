#include "semantic/analyser/analyser.h"
#include <cstdio>
using namespace xenon::semantic;
using xenon::source::Span;
namespace A = xenon::ast;
struct CollectingSink : xenon::diagnostics::DiagnosticCollector {
  bool has(std::string_view text) const {
    for (const auto& diagnostic : diagnostics()) {
      if (diagnostic.message.find(text) != std::string::npos) return true;
    }
    return false;
  }
  const auto& all() const { return diagnostics(); }
};
static int fails = 0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL line %d: %s\n",__LINE__,#c); ++fails; } }while(0)
#define HAS(sink,txt) do{ if(!(sink).has(txt)){ std::printf("FAIL line %d: missing diagnostic '%s'\n",__LINE__,txt); for(auto&d:(sink).all()) std::printf("    %s\n",d.message.c_str()); ++fails; } }while(0)

// ---- a tiny source builder: every token gets its own span in `text`
struct B {
  std::string text;
  Span sp(std::string_view s){ uint32_t b=static_cast<uint32_t>(text.size()); text.append(s); uint32_t e=static_cast<uint32_t>(text.size()); text+=' '; return {xenon::source::FileID{0},b,e}; }
  static Span join(Span a,Span b){ return {a.file,a.start,b.end}; }
  A::PathPtr path(std::initializer_list<std::string_view> segs){
    std::vector<A::PathSegment> v; for(auto s:segs){ auto k=s[0]=='%'?A::PathSegmentKind::TypeName:s[0]=='$'?A::PathSegmentKind::CompileTimeName:A::PathSegmentKind::Identifier; v.push_back({k,sp(s)}); }
    return A::make_Path(join(v.front().span,v.back().span),std::move(v)); }
  A::NodePtr bt(A::BuiltinTypeKind k){ return A::make_BuiltinType(sp(A::to_string(k)),k); }
  A::NodePtr nt(std::initializer_list<std::string_view> segs){ auto p=path(segs); auto s=p->span; return A::make_NamedType(s,std::move(p)); }
  A::NodePtr ref(bool m,A::NodePtr in){ auto s=in->span; return A::make_RefType(s,m,std::move(in)); }
  A::NodePtr ptr(bool m,A::NodePtr in){ auto s=in->span; return A::make_PtrType(s,m,std::move(in)); }
  A::NodePtr arr_lit(std::string_view len,A::NodePtr el){ auto d=sp(len); auto n=A::make_IntLit(d,A::NumericBase::Decimal,d,std::nullopt,true); auto s=join(d,el->span); return A::make_ArrayType(s,std::move(n),std::move(el)); }
  A::NodePtr arr_name(std::string_view n,A::NodePtr el){ auto p=path({n}); auto sps=p->span; auto ne=A::make_NameRef(sps,std::move(p)); auto s=join(sps,el->span); return A::make_ArrayType(s,std::move(ne),std::move(el)); }
  A::NodePtr void_t(){ return nt({"void"}); }
  A::NodePtr field(bool pub,A::NodePtr t,std::string_view n){ auto ts=t->span; auto ns=sp(n); return A::make_FieldDecl(join(ts,ns),pub,std::move(t),ns); }
  A::AttributeLists attr(std::string_view name,std::optional<std::string_view> arg=std::nullopt){
    auto ns=sp(name); std::vector<A::ExpressionPtr> args; if(arg){ auto s=sp(*arg); args.push_back(A::make_StrLit(s,s)); }
    std::vector<A::AttributePtr> as; as.push_back(A::make_Attribute(ns,ns,std::move(args)));
    A::AttributeLists l; l.push_back(A::make_AttributeList(ns,std::move(as))); return l; }
  A::NodePtr type_decl(bool pub,std::string_view n,std::vector<A::NodePtr> members,A::AttributeLists attrs={}){ auto ns=sp(n); return A::make_TypeDecl(ns,pub,ns,A::DocComments{},std::move(attrs),std::move(members)); }
  A::NodePtr param(A::NodePtr t,std::string_view n){ auto ts=t->span; auto ns=sp(n); return A::make_Param(join(ts,ns),std::move(t),A::make_DeclName(ns,A::DeclNameKind::Identifier)); }
  A::NodePtr self(A::SelfParamKind k){ return A::make_SelfParam(sp("self"),k); }
  A::NodePtr func(bool pub,std::string_view n,std::vector<A::NodePtr> ps={},A::NodePtr ret=nullptr,A::NodePtr self_p=nullptr,A::AttributeLists at={}){ auto ns=sp(n); return A::make_FuncDecl(ns,pub,ns,std::move(self_p),std::move(ps),std::move(ret),nullptr,A::DocComments{},std::move(at)); }
  A::NodePtr method(bool pub,std::string_view n,A::NodePtr self_p,std::vector<A::NodePtr> ps={},A::NodePtr ret=nullptr,A::AttributeLists at={}){ auto ns=sp(n); return A::make_MethodDecl(ns,pub,ns,std::move(self_p),std::move(ps),std::move(ret),nullptr,A::DocComments{},std::move(at)); }
  A::NodePtr ext(bool pub,std::string_view n,std::vector<A::NodePtr> ps={},A::NodePtr ret=nullptr,A::AttributeLists at={}){ auto ns=sp(n); return A::make_ExternDecl(ns,pub,ns,std::move(ps),std::move(ret),A::DocComments{},std::move(at)); }
  A::NodePtr impl(A::PathPtr p,std::vector<A::NodePtr> members){ auto s=p->span; return A::make_ImplDecl(s,std::move(p),std::move(members)); }
  A::NodePtr var(A::StorageKind k,bool mut,A::NodePtr t,std::string_view n,bool init=true){
    auto ns=sp(n); auto kind=n[0]=='$'?A::DeclNameKind::CompileTimeName:A::DeclNameKind::Identifier; A::ExpressionPtr e; if(init){ bool is_bool=t&&t->kind==A::Kind::BuiltinType&&static_cast<A::BuiltinType&>(*t).type==A::BuiltinTypeKind::Bool;
      if(is_bool||!t||t->kind!=A::Kind::BuiltinType) e=A::make_BoolLit(sp("true"),true); else { auto d=sp("1"); e=A::make_IntLit(d,A::NumericBase::Decimal,d,std::nullopt,true); } }
    return A::make_VarDecl(ns,k,mut,std::move(t),A::make_DeclName(ns,kind),std::move(e)); }
};

struct File { std::string name; std::string text; A::SourceFilePtr ast; std::unique_ptr<xenon::source::SourceFile> source; };
// builds a file: module line (empty = global-scope), imports, items
static File file(B& b,std::string name,std::optional<std::string> module,std::vector<std::string> imports,std::vector<A::NodePtr> items){
  A::NodePtr m; if(module){ std::vector<std::string_view> segs; std::string_view v=*module; size_t i=0; std::vector<A::PathSegment> parts;
    while(i<=v.size()){ size_t j=v.find('.',i); if(j==std::string_view::npos) j=v.size(); parts.push_back({A::PathSegmentKind::Identifier,b.sp(v.substr(i,j-i))}); i=j+1; }
    auto s=B::join(parts.front().span,parts.back().span); m=A::make_ModuleDecl(s,A::make_Path(s,std::move(parts))); }
  std::vector<A::NodePtr> imps; for(auto& im:imports){ std::vector<A::PathSegment> parts; std::string_view v=im; size_t i=0;
    while(i<=v.size()){ size_t j=v.find('.',i); if(j==std::string_view::npos) j=v.size(); parts.push_back({A::PathSegmentKind::Identifier,b.sp(v.substr(i,j-i))}); i=j+1; }
    auto s=B::join(parts.front().span,parts.back().span); imps.push_back(A::make_ImportDecl(s,A::make_Path(s,std::move(parts)))); }
  File f; f.name=std::move(name); f.ast=A::make_SourceFile(Span{xenon::source::FileID{0},0,b.text.size()},std::move(m),std::move(imps),std::move(items)); f.text=b.text; f.source=std::make_unique<xenon::source::SourceFile>(xenon::source::FileID{0},f.name,f.text); return f; }

struct Run {
  std::vector<File> files; AnalyserInput input; CollectingSink sink; AnalyserResult result;
  void go(const std::vector<Pass>* passes=nullptr){
    for(auto& f:files){ SourceUnit u; u.source=f.source.get(); u.ast=f.ast.get(); input.units.push_back(u); }
    result = passes? Analyser::run(input,sink,*passes) : Analyser::run(input,sink); }
  AnalysisContext& ctx(){ return *result.context; }
};
using K=A::BuiltinTypeKind;
// the test's items are built with a fresh builder per file so spans index that file's own text
#define NEWFILE(var) B var;


using BO=A::BinaryOp; using UO=A::UnaryOp;
using E=A::ExpressionPtr;
struct X {
  B& b;
  E i(std::string_view d,const char* suffix=nullptr){ auto s=b.sp(d); std::optional<Span> sf; if(suffix) sf=b.sp(suffix); return A::make_IntLit(s,A::NumericBase::Decimal,s,sf,!suffix); }
  E f(std::string_view d){ auto s=b.sp(d); return A::make_FloatLit(s,A::NumericBase::Decimal,s,std::nullopt,true); }
  E t(bool v){ return A::make_BoolLit(b.sp(v?"true":"false"),v); }
  E nm(std::initializer_list<std::string_view> segs){ auto p=b.path(segs); auto s=p->span; return A::make_NameRef(s,std::move(p)); }
  E un(UO op,E e){ auto s=b.sp("op"); return A::make_UnaryExpr(B::join(s,e->span),op,std::move(e)); }
  E bin(BO op,E l,E r){ auto s=b.sp("op"); return A::make_BinaryExpr(B::join(l->span,B::join(s,r->span)),op,std::move(l),std::move(r)); }
  E cond(E c,E a,E d){ auto s=B::join(c->span,d->span); return A::make_CondExpr(s,std::move(c),std::move(a),std::move(d)); }
  E cast(A::CastKind k,A::NodePtr ty,E e){ auto s=B::join(ty->span,e->span); return A::make_CastExpr(s,k,std::move(ty),std::move(e)); }
  E size(A::NodePtr ty){ auto s=ty->span; return A::make_SizeofExpr(s,std::move(ty)); }
  E limit(A::NumericLimitKind k,A::NodePtr ty){ auto s=ty->span; return A::make_NumericLimitExpr(s,k,std::move(ty)); }
  E arr(std::vector<E> els,A::NodePtr ty=nullptr){ auto s=b.sp("[]"); return A::make_ArrayLit(s,std::move(ty),std::move(els)); }
  E call(E callee){ auto s=callee->span; return A::make_CallExpr(s,std::move(callee)); }
  A::NodePtr cst(A::NodePtr t,std::string_view n,E init,bool pub=false){ auto ns=b.sp(n); auto d=A::make_VarDecl(ns,A::StorageKind::Const,false,std::move(t),A::make_DeclName(ns,A::DeclNameKind::CompileTimeName),std::move(init)); static_cast<A::VarDecl&>(*d).is_public=pub; return d; }
  A::NodePtr stat(A::NodePtr t,std::string_view n,E init){ auto ns=b.sp(n); return A::make_VarDecl(ns,A::StorageKind::Static,false,std::move(t),A::make_DeclName(ns,A::DeclNameKind::Identifier),std::move(init)); }
};

static ConstantSymbol* constant(Run& r,const char* module,const char* name){
  auto& c=r.ctx(); auto* m=c.symbols.find_module(module); if(!m) return nullptr;
  auto* e=c.scopes.file(*m).find_local(c.symbols.find_name(name),Sigil::Constant); return e?static_cast<ConstantSymbol*>(e->symbol):nullptr; }
static std::optional<int64_t> ival(Run& r,const char* n){ auto* c=constant(r,"m",n); if(!c||!c->value||!c->value->is_integer()) return std::nullopt; return c->value->as_integer().to_i64(); }
static std::optional<double> fval(Run& r,const char* n){ auto* c=constant(r,"m",n); if(!c||!c->value||!c->value->is_float()) return std::nullopt; return detail::float_value(*c->value); }
static bool failed(Run& r,const char* n){ auto* c=constant(r,"m",n); return c&&c->state==ConstState::Failed; }

int main(){
  // ---- values, including use before declaration and cross-constant use
  {
    Run r; B b; X x{b}; std::vector<A::NodePtr> it;
    it.push_back(x.cst(b.bt(K::I32),"$LATE_USER",x.bin(BO::Add,x.nm({"$LATER"}),x.i("1"))));      // used before declared
    it.push_back(x.cst(b.bt(K::I32),"$LATER",x.bin(BO::Multiply,x.i("6"),x.i("7"))));
    it.push_back(x.cst(b.bt(K::U64),"$SHIFTED",x.bin(BO::ShiftLeft,x.i("1"),x.i("40"))));        // pending left operand, count default
    it.push_back(x.cst(b.bt(K::I64),"$MIXED",x.bin(BO::Add,x.nm({"$LATER"}),x.i("1","i64"))));   // i32 + i64: mismatch is an error
    it.push_back(x.cst(b.bt(K::I64),"$SIGNMIX",x.bin(BO::Add,x.nm({"$LATER"}),x.i("1","u32"))));
    it.push_back(x.cst(b.bt(K::F64),"$HALF",x.bin(BO::Divide,x.f("1.0"),x.f("2.0"))));
    it.push_back(x.cst(b.bt(K::I32),"$NEG",x.un(UO::Negate,x.i("2147483648"))));                 // -2^31 fits
    it.push_back(x.cst(b.bt(K::I32),"$TOOBIG",x.i("2147483648")));
    it.push_back(x.cst(b.bt(K::I8),"$OVF",x.bin(BO::Add,x.i("127","i8"),x.i("1"))));
    it.push_back(x.cst(b.bt(K::I32),"$DIV0",x.bin(BO::Divide,x.i("1"),x.i("0"))));
    it.push_back(x.cst(b.bt(K::Bool),"$CMP",x.bin(BO::LogicalAnd,x.bin(BO::Less,x.i("1"),x.i("2")),x.t(true))));
    it.push_back(x.cst(b.bt(K::I32),"$PICK",x.cond(x.t(false),x.bin(BO::Divide,x.i("1"),x.i("0")),x.i("9"))));   // untaken arm never evaluated
    it.push_back(x.cst(b.bt(K::U8),"$CAST",x.cast(A::CastKind::Truncate,b.bt(K::U8),x.i("300"))));
    it.push_back(x.cst(b.bt(K::U8),"$CAST_BAD",x.cast(A::CastKind::Cast,b.bt(K::U8),x.i("300"))));
    it.push_back(x.cst(b.bt(K::Usize),"$SZ",x.size(b.bt(K::U32))));
    it.push_back(x.cst(b.bt(K::I8),"$MINI8",x.limit(A::NumericLimitKind::Min,b.bt(K::I8))));
    it.push_back(x.cst(b.bt(K::F32),"$EPS",x.limit(A::NumericLimitKind::Epsilon,b.bt(K::F32))));
    it.push_back(x.cst(b.bt(K::I32),"$MISMATCH",x.t(true)));
    it.push_back(x.cst(b.bt(K::I32),"$FROM_CALL",x.call(x.nm({"f"}))));
    it.push_back(x.cst(b.bt(K::I32),"$FROM_VOL",x.call(x.nm({"$volatile_read"}))));
    { auto place=x.nm({"v"}); auto sp=place->span; it.push_back(x.cst(b.bt(K::I32),"$FROM_REF",A::make_RefExpr(sp,A::RefPtrKind::Ref,false,std::move(place)))); }
    { auto place=x.nm({"v"}); auto sp=place->span; it.push_back(x.cst(b.bt(K::I32),"$FROM_PTR",A::make_PtrExpr(sp,A::RefPtrKind::Ptr,false,std::move(place)))); }
    it.push_back(x.cst(b.bt(K::I32),"$FROM_VAR",x.nm({"variable"})));
    it.push_back(x.cst(b.bt(K::I32),"$UNKNOWN",x.nm({"$NOPE"})));
    it.push_back(x.cst(b.bt(K::I32),"$DEPENDS_ON_FAILED",x.bin(BO::Add,x.nm({"$DIV0"}),x.i("1"))));
    r.files.push_back(file(b,"m.xe","m",{},std::move(it))); r.go();
    CHECK(ival(r,"LATER")==42); CHECK(ival(r,"LATE_USER")==43);
    CHECK(ival(r,"SHIFTED")==(1ll<<40));
    CHECK(fval(r,"HALF")==0.5);
    CHECK(ival(r,"NEG")==-2147483648ll); HAS(r.sink,"the value does not fit in `i32`"); CHECK(failed(r,"TOOBIG"));
    CHECK(ival(r,"MIXED")==43);   // i32 + i64 widens to i64 (common type)
    HAS(r.sink,"no common type for `i32` and `u32`"); CHECK(failed(r,"SIGNMIX"));
    HAS(r.sink,"integer overflow in a constant expression"); CHECK(failed(r,"OVF"));
    HAS(r.sink,"division by zero"); CHECK(failed(r,"DIV0"));
    auto* cmp=constant(r,"m","CMP"); CHECK(cmp&&cmp->value&&cmp->value->as_bool());
    CHECK(ival(r,"PICK")==9);
    CHECK(ival(r,"CAST")==44); HAS(r.sink,"cannot be converted by this cast"); CHECK(failed(r,"CAST_BAD"));
    CHECK(ival(r,"SZ")==4); CHECK(ival(r,"MINI8")==-128);
    CHECK(fval(r,"EPS")==(double)std::numeric_limits<float>::epsilon());
    HAS(r.sink,"expected `i32`, found `bool`");
    HAS(r.sink,"a call is not allowed in a constant expression"); HAS(r.sink,"`variable` is not a constant");
    HAS(r.sink,"`$volatile_read` is not allowed"); HAS(r.sink,"`$ref` is not allowed"); HAS(r.sink,"`$ptr` is not allowed");   // call / variable
    HAS(r.sink,"unknown constant `$NOPE`");
    CHECK(failed(r,"DEPENDS_ON_FAILED"));
    // one diagnostic per mistake: the dependent of a failed constant adds nothing
    size_t div0=0; for(auto&d:r.sink.all()) if(d.message.find("division by zero")!=std::string::npos) ++div0; CHECK(div0==1);
  }
  // ---- cycles
  {
    Run r; B b; X x{b}; std::vector<A::NodePtr> it;
    it.push_back(x.cst(b.bt(K::I32),"$A",x.bin(BO::Add,x.nm({"$B"}),x.i("1"))));
    it.push_back(x.cst(b.bt(K::I32),"$B",x.nm({"$C"})));
    it.push_back(x.cst(b.bt(K::I32),"$C",x.nm({"$A"})));
    it.push_back(x.cst(b.bt(K::I32),"$SELF",x.nm({"$SELF"})));
    r.files.push_back(file(b,"m.xe","m",{},std::move(it))); r.go();
    HAS(r.sink,"depends on itself: $A -> $B -> $C -> $A"); HAS(r.sink,"depends on itself: $SELF -> $SELF");
    CHECK(r.sink.error_count()==2);
    CHECK(failed(r,"A")&&failed(r,"B")&&failed(r,"C")&&failed(r,"SELF"));
  }
  // ---- array lengths from constants, in fields and types
  {
    Run r; B b; X x{b}; std::vector<A::NodePtr> it;
    it.push_back(x.cst(b.bt(K::Usize),"$N",x.bin(BO::Multiply,x.i("2"),x.i("3"))));
    std::vector<A::NodePtr> fs; fs.push_back(b.field(false,b.arr_name("$N",b.bt(K::U8)),"bytes"));
    it.push_back(b.type_decl(false,"%Buf",std::move(fs)));
    it.push_back(x.cst(b.bt(K::Usize),"$BUF_SIZE",x.size(b.nt({"%Buf"}))));
    it.push_back(x.cst(b.bt(K::Usize),"$ZERO",x.bin(BO::Subtract,x.i("1"),x.i("1"))));
    std::vector<A::NodePtr> fz; fz.push_back(b.field(false,b.arr_name("$ZERO",b.bt(K::U8)),"bad"));
    it.push_back(b.type_decl(false,"%Bad",std::move(fz)));
    r.files.push_back(file(b,"m.xe","m",{},std::move(it))); r.go();
    CHECK(ival(r,"BUF_SIZE")==6);
    HAS(r.sink,"an array length must be at least 1");
  }
  // ---- aggregates and non-constant forms
  {
    Run r; B b; X x{b}; std::vector<A::NodePtr> it;
    std::vector<E> els; els.push_back(x.i("1")); els.push_back(x.i("2")); els.push_back(x.i("3"));
    it.push_back(x.cst(b.arr_lit("3",b.bt(K::I32)),"$ARR",x.arr(std::move(els))));
    std::vector<E> wrong; wrong.push_back(x.i("1")); wrong.push_back(x.t(true));
    it.push_back(x.cst(b.arr_lit("2",b.bt(K::I32)),"$ARR_BAD",x.arr(std::move(wrong))));
    it.push_back(x.cst(b.arr_lit("2",b.bt(K::I32)),"$ARR_LEN",x.arr({})));
    r.files.push_back(file(b,"m.xe","m",{},std::move(it))); r.go();
    auto* a=constant(r,"m","ARR"); CHECK(a&&a->value&&a->value->is_aggregate()&&a->value->as_aggregate().size()==3);
    CHECK(failed(r,"ARR_BAD")); CHECK(failed(r,"ARR_LEN")); HAS(r.sink,"at least one element");
  }
  // ---- impl constants (`%T.$K`), and visibility across modules
  {
    Run r;
    { B b; X x{b}; std::vector<A::NodePtr> pf; pf.push_back(b.field(true,b.bt(K::F64),"x"));
      std::vector<A::NodePtr> it; it.push_back(b.type_decl(true,"%P",std::move(pf)));
      it.push_back(x.cst(b.bt(K::I32),"$OPEN",x.i("1"),true)); it.push_back(x.cst(b.bt(K::I32),"$HIDDEN",x.i("2")));
      std::vector<A::NodePtr> im; im.push_back(x.cst(b.bt(K::I32),"$LIMIT",x.i("10"),true)); im.push_back(x.cst(b.bt(K::I32),"$SECRET",x.i("11")));
      im.push_back(x.stat(b.bt(K::U32),"count",x.i("5")));
      it.push_back(b.impl(b.path({"%P"}),std::move(im)));
      r.files.push_back(file(b,"geo.xe","geo",{},std::move(it))); }
    { B b; X x{b}; std::vector<A::NodePtr> it;
      it.push_back(x.cst(b.bt(K::I32),"$VIA_TYPE",x.nm({"geo","%P","$LIMIT"})));
      it.push_back(x.cst(b.bt(K::I32),"$PRIVATE_USE",x.nm({"geo","%P","$SECRET"})));
      it.push_back(x.cst(b.bt(K::I32),"$MOD_PUB",x.nm({"geo","$OPEN"})));
      it.push_back(x.cst(b.bt(K::I32),"$MOD_PRIVATE",x.nm({"geo","$HIDDEN"})));
      r.files.push_back(file(b,"m.xe","m",{"geo"},std::move(it))); }
    r.go();
    for(auto&d:r.sink.all()) std::printf("  diag: %s\n",d.message.c_str());
    CHECK(ival(r,"VIA_TYPE")==10 && ival(r,"MOD_PUB")==1);
    CHECK(failed(r,"PRIVATE_USE")); CHECK(failed(r,"MOD_PRIVATE"));
    HAS(r.sink,"constant `$SECRET` is private"); HAS(r.sink,"constant `$HIDDEN` is private to module `geo`");
    CHECK(r.sink.error_count()==2);
    auto* lim=[&]{ auto* t=r.ctx().symbols.find_module("geo"); auto* e=r.ctx().scopes.file(*t).find_local(r.ctx().symbols.find_name("P"),Sigil::Type); return static_cast<TypeSymbol*>(e->symbol); }();
    auto* m=lim->find_member(r.ctx().symbols.find_name("LIMIT")); CHECK(m&&m->constant->state==ConstState::Evaluated&&m->constant->value->as_integer().to_i64()==10);
    auto* sm=lim->find_member(r.ctx().symbols.find_name("count")); CHECK(sm&&sm->static_binding->state==ConstState::Evaluated);
  }
  // ---- unused imports are reported only once body checking has marked uses
  {
    Run r; B b; std::vector<A::NodePtr> it;
    r.files.push_back(file(b,"a.xe","a",{},{})); 
    { B b2; r.files.push_back(file(b2,"u.xe","u",{"a"},{})); }
    r.go(); HAS(r.sink,"unused import `a`");   // body checking ran without errors, so the report is trustworthy
  }
  std::printf(fails?"%d FAILED\n":"ok\n",fails); return fails!=0;
}
