#include "semantic/analyser/analyser.h"
#include "semantic/typed_ast/verify.h"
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


using BK=A::BuiltinTypeKind; using BO=A::BinaryOp;
struct X {
  B& b; explicit X(B& bb):b(bb){}
  A::ExpressionPtr num(std::string_view d,std::optional<std::string_view> suf=std::nullopt){ auto s=b.sp(d); std::optional<Span> sf; if(suf) sf=b.sp(*suf); return A::make_IntLit(s,A::NumericBase::Decimal,s,sf,!suf); }
  A::ExpressionPtr tru(){ return A::make_BoolLit(b.sp("true"),true); }
  A::ExpressionPtr nm(std::initializer_list<std::string_view> segs){ auto p=b.path(segs); auto s=p->span; return A::make_NameRef(s,std::move(p)); }
  A::ExpressionPtr bin(BO op,A::ExpressionPtr l,A::ExpressionPtr r){ auto s=B::join(l->span,r->span); return A::make_BinaryExpr(s,op,std::move(l),std::move(r)); }
  A::ExpressionPtr call(A::ExpressionPtr callee,std::vector<A::ExpressionPtr> args){ auto s=callee->span; for(auto&a:args) s=B::join(s,a->span); return A::make_CallExpr(s,std::move(callee),std::move(args)); }
  A::ExpressionPtr field(A::ExpressionPtr base,std::string_view n){ auto fs=b.sp(n); return A::make_FieldExpr(B::join(base->span,fs),std::move(base),fs); }
  A::StatementPtr ret(A::ExpressionPtr e=nullptr){ auto s=b.sp("return"); if(e) s=B::join(s,e->span); return A::make_ReturnStmt(s,std::move(e)); }
  A::StatementPtr let(bool mut,A::NodePtr t,std::string_view n,A::ExpressionPtr init){ auto ns=b.sp(n); return A::make_VarDecl(ns,A::StorageKind::Let,mut,std::move(t),A::make_DeclName(ns,A::DeclNameKind::Identifier),std::move(init)); }
  A::StatementPtr assign(A::ExpressionPtr t,A::ExpressionPtr v){ auto s=B::join(t->span,v->span); return A::make_AssignStmt(s,A::AssignOp::Assign,std::move(t),std::move(v)); }
  A::StatementPtr expr(A::ExpressionPtr e){ auto s=e->span; return A::make_ExprStmt(s,std::move(e)); }
  std::unique_ptr<A::Block> block(std::vector<A::StatementPtr> st){ auto s=b.sp("{"); return A::make_Block(s,std::move(st)); }
  A::StatementPtr iff(A::ExpressionPtr c,std::vector<A::StatementPtr> t,std::optional<std::vector<A::StatementPtr>> e=std::nullopt){ auto s=b.sp("if"); A::NodePtr els; if(e) els=block(std::move(*e)); return A::make_IfStmt(s,std::move(c),block(std::move(t)),std::move(els)); }
  A::NodePtr fn(bool pub,std::string_view n,std::vector<A::NodePtr> ps,A::NodePtr rt,std::vector<A::StatementPtr> body){ auto ns=b.sp(n); return A::make_FuncDecl(ns,pub,ns,nullptr,std::move(ps),std::move(rt),block(std::move(body)),A::DocComments{},A::AttributeLists{}); }
};
struct Run {
  std::vector<File> files; AnalyserInput input; CollectingSink sink; AnalyserResult result;
  void go(const std::vector<Pass>* passes=nullptr){
    for(auto& f:files){ SourceUnit u; u.source=f.source.get(); u.ast=f.ast.get(); input.units.push_back(u); }
    result = passes? Analyser::run(input,sink,*passes) : Analyser::run(input,sink); }
  AnalysisContext& ctx(){ return *result.context; }
};
static bool verified(Run& r){
  auto d=tast::verify(r.result.program); for(auto&m:d) std::printf("    verify: %s: %s\n",m.function.c_str(),m.message.c_str()); return d.empty(); }
static void dump(Run& r){ for(auto&d:r.sink.all()) std::printf("    %s\n",d.message.c_str()); }
static tast::Function* find_fn(Run& r,std::string_view n){ for(auto& f:r.result.program.functions) if(f->name==n) return f.get(); return nullptr; }

int main(){
  // ---- ordinary and compile-time constants occupy distinct name forms
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(BK::I32),"MAX"));
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(BK::I32),"$MAX"));
    std::vector<A::StatementPtr> body;
    body.push_back(x.ret(x.bin(BO::Add,x.nm({"MAX"}),x.nm({"$MAX"}))));
    it.push_back(x.fn(true,"read_constants",{},b.bt(BK::I32),std::move(body)));
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go();
    dump(r); CHECK(r.sink.error_count()==0); CHECK(verified(r));
  }
  // ---- arithmetic, let, return, calls with literal defaulting
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.bt(BK::I32),"a")); ps.push_back(b.param(b.bt(BK::I32),"c"));
      std::vector<A::StatementPtr> s; s.push_back(x.let(false,nullptr,"t",x.bin(BO::Add,x.nm({"a"}),x.nm({"c"})))); s.push_back(x.ret(x.bin(BO::Multiply,x.nm({"t"}),x.num("2"))));
      it.push_back(x.fn(true,"add",std::move(ps),b.bt(BK::I32),std::move(s))); }
    { std::vector<A::StatementPtr> s; s.push_back(x.let(false,nullptr,"v",x.call(x.nm({"add"}),[&]{std::vector<A::ExpressionPtr> a; a.push_back(x.num("1")); a.push_back(x.num("2")); return a;}()))); s.push_back(x.ret());
      it.push_back(x.fn(false,"main",{},nullptr,std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go();
    dump(r); CHECK(r.sink.error_count()==0); CHECK(verified(r)); CHECK(find_fn(r,"add")&&find_fn(r,"main"));
  }
  // ---- missing return on one path, and an assignment to an immutable local
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.bt(BK::Bool),"p"));
      std::vector<A::StatementPtr> s; { std::vector<A::StatementPtr> t; t.push_back(x.ret(x.num("1"))); s.push_back(x.iff(x.nm({"p"}),std::move(t))); }
      it.push_back(x.fn(true,"f",std::move(ps),b.bt(BK::I32),std::move(s))); }
    { std::vector<A::StatementPtr> s; s.push_back(x.let(false,b.bt(BK::I32),"v",x.num("1"))); s.push_back(x.assign(x.nm({"v"}),x.num("2"))); s.push_back(x.ret());
      it.push_back(x.fn(true,"g",{},nullptr,std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go();
    HAS(r.sink,"does not return a value on every path"); HAS(r.sink,"immutable");
  }
  // ---- if/else that returns on both paths is fine; literal out of range is reported
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.bt(BK::Bool),"p"));
      std::vector<A::StatementPtr> s; { std::vector<A::StatementPtr> t,e; t.push_back(x.ret(x.num("1"))); e.push_back(x.ret(x.num("2"))); s.push_back(x.iff(x.nm({"p"}),std::move(t),std::move(e))); }
      it.push_back(x.fn(true,"f",std::move(ps),b.bt(BK::I32),std::move(s))); }
    { std::vector<A::StatementPtr> s; s.push_back(x.let(false,b.bt(BK::U8),"v",x.num("300"))); s.push_back(x.ret());
      it.push_back(x.fn(true,"g",{},nullptr,std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go();
    CHECK(r.sink.error_count()==1); dump(r);
  }
  // ---- use before definite assignment is an error; unknown names are reported
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    { std::vector<A::StatementPtr> s; s.push_back(x.let(true,b.bt(BK::I32),"v",nullptr)); s.push_back(x.ret(x.nm({"v"})));
      it.push_back(x.fn(true,"f",{},b.bt(BK::I32),std::move(s))); }
    { std::vector<A::StatementPtr> s; s.push_back(x.ret(x.nm({"nope"})));
      it.push_back(x.fn(true,"g",{},b.bt(BK::I32),std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go(); dump(r);
    CHECK(r.sink.error_count()==2);
  }
  // ---- a call that matches nothing lists candidates
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.bt(BK::I32),"a"));
      it.push_back(x.fn(true,"take",std::move(ps),nullptr,[&]{std::vector<A::StatementPtr> s; s.push_back(x.ret()); return s;}())); }
    { std::vector<A::StatementPtr> s; s.push_back(x.expr(x.call(x.nm({"take"}),[&]{std::vector<A::ExpressionPtr> a; a.push_back(x.tru()); return a;}()))); s.push_back(x.ret());
      it.push_back(x.fn(true,"g",{},nullptr,std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go(); dump(r);
    HAS(r.sink,"no function `take` accepts arguments");
  }
  // ---- raw dereference needs unsafe; pointer arithmetic types; ptr - ptr is isize
  {
    Run r; B b; X x(b); std::vector<A::NodePtr> it;
    auto deref=[&](){ auto n=x.nm({"p"}); auto sp=n->span; return A::make_UnaryExpr(sp,A::UnaryOp::Dereference,std::move(n)); };
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.ptr(false,b.bt(BK::I32)),"p"));
      std::vector<A::StatementPtr> s; s.push_back(x.ret(deref()));
      it.push_back(x.fn(true,"bad",std::move(ps),b.bt(BK::I32),std::move(s))); }
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.ptr(false,b.bt(BK::I32)),"p"));
      std::vector<A::StatementPtr> in; in.push_back(x.ret(deref()));
      std::vector<A::StatementPtr> s; { auto sp=b.sp("unsafe"); s.push_back(A::make_UnsafeBlock(sp,x.block(std::move(in)))); }
      it.push_back(x.fn(true,"good",std::move(ps),b.bt(BK::I32),std::move(s))); }
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.ptr(false,b.bt(BK::I32)),"p")); ps.push_back(b.param(b.ptr(false,b.bt(BK::I32)),"q"));
      std::vector<A::StatementPtr> s; s.push_back(x.ret(x.bin(BO::Subtract,x.nm({"p"}),x.nm({"q"}))));
      it.push_back(x.fn(true,"diff",std::move(ps),b.bt(BK::Isize),std::move(s))); }
    { std::vector<A::NodePtr> ps; ps.push_back(b.param(b.ptr(false,b.bt(BK::I32)),"p"));
      std::vector<A::StatementPtr> s; s.push_back(x.ret(x.bin(BO::Add,x.nm({"p"}),x.num("1"))));
      it.push_back(x.fn(true,"next",std::move(ps),b.ptr(false,b.bt(BK::I32)),std::move(s))); }
    r.files.push_back(file(b,"a.xe","a",{},std::move(it))); r.go(); dump(r);
    CHECK(r.sink.error_count()==1); CHECK(r.sink.has("unsafe"));
  }
  std::printf(fails?"%d FAILED\n":"ok\n",fails); return fails!=0;
}
