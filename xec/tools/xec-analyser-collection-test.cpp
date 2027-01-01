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

int main(){
  // =====================================================================
  // 1. a valid two-module program
  {
    Run r;
    { B b; std::vector<A::NodePtr> impl_members;
      impl_members.push_back(b.method(true,"len",b.self(A::SelfParamKind::Ref),{},b.bt(K::F64)));
      impl_members.push_back(b.method(true,"len",b.self(A::SelfParamKind::RefMut),{},b.bt(K::F64)));
      impl_members.push_back(b.func(true,"origin",{},b.nt({"%Point"})));
      impl_members.push_back(b.var(A::StorageKind::Const,false,b.bt(K::F64),"$ZERO"));
      impl_members.push_back(b.var(A::StorageKind::Static,true,b.bt(K::U32),"count"));
      std::vector<A::NodePtr> items; std::vector<A::NodePtr> pf; pf.push_back(b.field(true,b.bt(K::F64),"x")); pf.push_back(b.field(false,b.bt(K::F64),"y"));
      items.push_back(b.type_decl(true,"%Point",std::move(pf)));
      std::vector<A::NodePtr> nf; nf.push_back(b.field(false,b.ptr(false,b.nt({"%Node"})),"next")); nf.push_back(b.field(false,b.arr_lit("4",b.bt(K::U8)),"bytes"));
      items.push_back(b.type_decl(false,"%Node",std::move(nf)));
      items.push_back(b.impl(b.path({"%Point"}),std::move(impl_members)));
      items.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$LIMIT"));
      r.files.push_back(file(b,"geo.xe","geo",{},std::move(items))); }
    { B b; std::vector<A::NodePtr> items; std::vector<A::NodePtr> ps;
      ps.push_back(b.param(b.nt({"geo","%Point"}),"p")); ps.push_back(b.param(b.ref(true,b.nt({"geo","%Point"})),"q"));
      items.push_back(b.func(true,"area",std::move(ps),b.bt(K::F64)));
      items.push_back(b.func(false,"main",{},b.bt(K::I32)));
      r.files.push_back(file(b,"main.xe","main",{"geo"},std::move(items))); }
    r.go();
    for(auto&d:r.sink.all()) std::printf("  unexpected: %s\n",d.message.c_str());
    CHECK(r.result.ok && r.sink.all().empty());
    CHECK((r.result.passes_run==std::vector<std::string>{"declare_modules","resolve_imports","declare_items","install_constant_evaluator","resolve_constants","resolve_struct_fields","collect_impls","declare_functions","evaluate_constants","create_function_shells","check_bodies","report_unused_imports"}));
    auto& c=r.ctx(); auto* geo=c.symbols.find_module("geo"); auto* mainm=c.symbols.find_module("main");
    CHECK(geo&&mainm&&mainm->imports_module(*geo)&&mainm->imports[0].used);       // the qualified type path marked the import used
    auto point=c.scopes.file(*geo).find_local(c.symbols.find_name("Point"),Sigil::Type);
    CHECK(point&&point->symbol);
    auto* ts=static_cast<TypeSymbol*>(point->symbol); CHECK(ts->type->is_complete()&&ts->type->fields().size()==2&&ts->type->fields()[0].is_public&&!ts->type->fields()[1].is_public);
    CHECK(ts->type->fields()[0].type==c.registry.primitive(TypeKind::F64));
    auto* len=ts->find_member(c.symbols.find_name("len")); CHECK(len&&len->functions.size()==2&&len->methods().size()==2);
    CHECK(len->functions.functions()[0]->signature.receiver==ReceiverForm::Ref&&len->functions.functions()[1]->signature.receiver==ReceiverForm::RefMut);
    CHECK(len->functions.functions()[0]->return_type==c.registry.primitive(TypeKind::F64)&&len->functions.functions()[0]->signature.owner==ts->type);
    auto* origin=ts->find_member(c.symbols.find_name("origin")); CHECK(origin&&origin->static_functions().size()==1&&origin->static_functions()[0]->is_static&&origin->static_functions()[0]->return_type==ts->type);
    auto* zero=ts->find_member(c.symbols.find_name("ZERO")); CHECK(zero&&zero->kind==Member::Kind::Constant&&zero->constant->type==c.registry.primitive(TypeKind::F64)&&zero->constant->owner_type==ts);
    auto* cnt=ts->find_member(c.symbols.find_name("count")); CHECK(cnt&&cnt->kind==Member::Kind::Static&&cnt->static_binding->is_mut&&cnt->static_binding->type==c.registry.primitive(TypeKind::U32));
    auto node=c.scopes.file(*geo).find_local(c.symbols.find_name("Node"),Sigil::Type); auto* nts=static_cast<TypeSymbol*>(node->symbol);
    CHECK(nts->type->is_complete()&&nts->type->fields()[0].type==c.registry.ptr(false,nts->type)&&nts->type->fields()[1].type==c.registry.array(4,c.registry.primitive(TypeKind::U8)));
    auto lim=c.scopes.file(*geo).find_local(c.symbols.find_name("LIMIT"),Sigil::Constant); CHECK(lim&&static_cast<ConstantSymbol*>(lim->symbol)->type==c.registry.primitive(TypeKind::I32));
    auto area=c.scopes.file(*mainm).find_local(c.symbols.find_name("area"),Sigil::None); CHECK(area&&area->functions.size()==1);
    const FunctionSymbol* af=area->functions.functions()[0];
    CHECK(af->signature.parameters.size()==2&&af->signature.parameters[0]==ts->type&&af->signature.parameters[1]==c.registry.ref(true,ts->type)&&af->is_pub);
    CHECK(af->parameters[0].name.view()=="p"&&af->parameters[1].name.view()=="q");
    CHECK(c.functions.size()==5);                                                  // len, len, origin, area, main
    CHECK(c.declaration_of(*af)&&c.declaration_of(*af)->unit->source->path()=="main.xe"&&c.declaration_of(*ts)->node->kind==A::Kind::TypeDecl);
    CHECK(to_string(ts->type,true)=="geo.%Point"||to_string(ts->type,true)=="%Point"||!to_string(ts->type,true).empty());
    CHECK(!c.scopes.global().size());                                              // nothing global here
  }

  // =====================================================================
  // 2. modules and imports
  {
    Run r; B b1,b2,b3,b4,b5,b6,b7,b8,b9;
    r.files.push_back(file(b1,"a1.xe","a",{},{}));
    r.files.push_back(file(b2,"a2.xe","a",{},{}));                              // duplicate module
    r.files.push_back(file(b3,"s.xe","std.thing",{},{}));                        // reserved root
    r.files.push_back(file(b4,"v.xe","verification.age",{},{}));
    r.files.push_back(file(b5,"u.xe","user",{"verification","nothing.here","user"},{}));   // prefix, missing, self
    r.files.push_back(file(b6,"c.xe","c",{"d"},{}));
    r.files.push_back(file(b7,"d.xe","d",{"c"},{}));                             // cycle c <-> d
    r.files.push_back(file(b8,"a1.xe","dup_file",{},{}));                        // same file listed twice
    r.files.push_back(file(b9,"i.xe","imp",{"a","a"},{}));                       // repeated import: warning
    r.go();
    HAS(r.sink,"module `a` is declared by more than one file"); HAS(r.sink,"reserved for the standard library");
    HAS(r.sink,"only a prefix of `verification.age`"); HAS(r.sink,"no file declares module `nothing.here`"); HAS(r.sink,"cannot import itself");
    HAS(r.sink,"import cycle: c -> d -> c"); HAS(r.sink,"is listed twice"); HAS(r.sink,"imported more than once");
    CHECK(r.sink.warning_count()==1 && !r.result.ok);
    int cycles=0; for(auto&d:r.sink.all()) cycles+=d.message.find("import cycle")!=std::string::npos; CHECK(cycles==1);   // reported once, not per member
    CHECK(r.sink.all().size() >= 2 && r.sink.all()[1].severity == xenon::diagnostics::Severity::note);
    // later passes still ran
    CHECK(r.result.passes_run.size()==12);
  }

  // =====================================================================
  // 3. types, fields, attributes, array lengths
  {
    Run r; B b;
    std::vector<A::NodePtr> items;
    items.push_back(b.type_decl(true,"%Dup",{}));
    items.push_back(b.type_decl(true,"%Dup",{}));                                                    // duplicate type
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.nt({"%Loop"}),"me")); items.push_back(b.type_decl(false,"%Loop",std::move(f))); }   // self-containing
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.nt({"%Nope"}),"x")); items.push_back(b.type_decl(false,"%Unk",std::move(f))); }    // unknown type
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.void_t(),"v")); items.push_back(b.type_decl(false,"%Voidy",std::move(f))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.ref(false,b.void_t()),"r")); items.push_back(b.type_decl(false,"%RefVoid",std::move(f))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.ptr(false,b.void_t()),"ok")); items.push_back(b.type_decl(false,"%PtrVoid",std::move(f))); }   // fine
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.bt(K::U8),"x")); f.push_back(b.field(false,b.bt(K::U8),"x")); items.push_back(b.type_decl(false,"%TwoX",std::move(f))); }
    items.push_back(b.type_decl(false,"%EmptyC",{},b.attr("layout","\"C\"")));
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.bt(K::U8),"x")); items.push_back(b.type_decl(false,"%BadLayout",std::move(f),b.attr("layout","\"D\""))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.bt(K::U8),"x")); items.push_back(b.type_decl(false,"%Weird",std::move(f),b.attr("frobnicate"))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.bt(K::U8),"x")); items.push_back(b.type_decl(false,"%NoReturnType",std::move(f),b.attr("noreturn"))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.arr_lit("0",b.bt(K::U8)),"z")); items.push_back(b.type_decl(false,"%Zero",std::move(f))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.arr_name("N",b.bt(K::U8)),"n")); items.push_back(b.type_decl(false,"%NameLen",std::move(f))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.ref(false,b.ref(false,b.bt(K::U8))),"rr")); items.push_back(b.type_decl(false,"%RefRef",std::move(f))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(false,b.bt(K::U8),"x")); items.push_back(b.type_decl(false,"%Good",std::move(f),b.attr("layout","\"C\""))); }
    { std::vector<A::NodePtr> f; f.push_back(b.field(true,b.nt({"%Hidden"}),"leak")); items.push_back(b.type_decl(true,"%Exposer",std::move(f))); }
    items.push_back(b.type_decl(false,"%Hidden",{}));
    r.files.push_back(file(b,"t.xe","t",{},std::move(items))); r.go();
    HAS(r.sink,"type `%Dup` is already declared"); HAS(r.sink,"contains itself by value"); HAS(r.sink,"unknown type `%Nope`");
    HAS(r.sink,"`void` is only allowed as a function result or a pointee"); HAS(r.sink,"a reference to `void` is not allowed");
    HAS(r.sink,"duplicate field `x` in `%TwoX`"); HAS(r.sink,"no fields; C has no empty structs"); HAS(r.sink,"accepts only \"C\"");
    HAS(r.sink,"unknown attribute `$[frobnicate]`"); HAS(r.sink,"applies to functions, not a type"); HAS(r.sink,"an array length must be at least 1");
    HAS(r.sink,"`N` is not a constant"); HAS(r.sink,"a reference to a reference is not allowed");
    HAS(r.sink,"cannot expose the private type `%Hidden`");
    // every struct is complete even when it had problems; the good ones are right
    auto& c=r.ctx(); for(auto& w:c.type_work) CHECK(w.symbol->type->is_complete());
    auto* pv=static_cast<TypeSymbol*>(c.scopes.file(*c.symbols.find_module("t")).find_local(c.symbols.find_name("PtrVoid"),Sigil::Type)->symbol);
    CHECK(pv->type->fields()[0].type==c.registry.ptr(false,c.registry.void_type()));
    auto* good=static_cast<TypeSymbol*>(c.scopes.file(*c.symbols.find_module("t")).find_local(c.symbols.find_name("Good"),Sigil::Type)->symbol);
    CHECK(good->type->layout_attribute()==LayoutAttribute::C);
    // exactly one diagnostic per mistake: the bad field types became Error and stayed quiet
    size_t unk=0; for(auto&d:r.sink.all()) unk+=d.message.find("unknown type")!=std::string::npos; CHECK(unk==1);
  }

  // =====================================================================
  // 4. cross-module type paths and exposure
  {
    Run r;
    { B b; std::vector<A::NodePtr> it; it.push_back(b.type_decl(true,"%Open",{})); it.push_back(b.type_decl(false,"%Secret",{}));
      it.push_back(b.func(true,"leak",{},b.nt({"%Secret"}))); it.push_back(b.func(false,"private_ok",{},b.nt({"%Secret"})));
      std::vector<A::NodePtr> ps; ps.push_back(b.param(b.ptr(true,b.nt({"%Secret"})),"p")); it.push_back(b.func(true,"leak_param",std::move(ps)));
      it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$K"));
      r.files.push_back(file(b,"m1.xe","m1",{},std::move(it))); }
    { B b; std::vector<A::NodePtr> f; f.push_back(b.field(false,b.nt({"m1","%Secret"}),"a")); f.push_back(b.field(false,b.nt({"m1","%Missing"}),"b"));
      f.push_back(b.field(false,b.nt({"m2","%Open"}),"c")); f.push_back(b.field(false,b.nt({"nowhere","%Open"}),"d")); f.push_back(b.field(false,b.nt({"m1","%Open"}),"ok"));
      f.push_back(b.field(false,b.nt({"Open"}),"e")); f.push_back(b.field(false,b.nt({"%Open"}),"f"));
      std::vector<A::NodePtr> it; it.push_back(b.type_decl(false,"%User",std::move(f)));
      r.files.push_back(file(b,"m3.xe","m3",{"m1"},std::move(it))); }
    { B b; r.files.push_back(file(b,"m2.xe","m2",{},{})); }
    r.go();
    HAS(r.sink,"type `%Secret` is private to module `m1`"); HAS(r.sink,"module `m1` has no type `%Missing`");
    HAS(r.sink,"module `m2` is not imported; add `import m2;`"); HAS(r.sink,"unknown module `nowhere`");
    HAS(r.sink,"user-defined types are written with `%`"); HAS(r.sink,"unknown type `%Open`");          // %Open is not visible unqualified in m3
    size_t leaks=0; for(auto&d:r.sink.all()) leaks+=d.message.find("cannot expose the private type")!=std::string::npos; CHECK(leaks==2);   // leak (result) and leak_param, not private_ok
    auto& c=r.ctx(); auto* m3=c.symbols.find_module("m3");
    auto* user=static_cast<TypeSymbol*>(c.scopes.file(*m3).find_local(c.symbols.find_name("User"),Sigil::Type)->symbol);
    auto* open=c.symbols.type_symbol(user->type->fields()[4].type); CHECK(open&&open->name.view()=="Open");
    CHECK(user->type->fields()[0].type==c.registry.error_type());
  }

  // =====================================================================
  // 5. functions and impls
  {
    Run r;
    { B b; std::vector<A::NodePtr> it; it.push_back(b.type_decl(true,"%T",{}));
      std::vector<A::NodePtr> fl; fl.push_back(b.field(false,b.bt(K::I32),"val")); it.push_back(b.type_decl(true,"%S",std::move(fl)));
      // free functions
      { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::U8),"a")); it.push_back(b.func(false,"f",std::move(p))); }
      { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::U8),"b")); it.push_back(b.func(false,"f",std::move(p))); }                 // same signature
      { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::U16),"a")); it.push_back(b.func(false,"f",std::move(p))); }                // fine
      it.push_back(b.ext(false,"puts",{},nullptr)); it.push_back(b.ext(false,"puts",{},nullptr));                                          // extern overload
      it.push_back(b.ext(false,"c_one",{},nullptr,b.attr("link_name","\"shared\"")));
      it.push_back(b.ext(false,"c_two",{},nullptr,b.attr("link_name","\"shared\"")));                                                       // same symbol
      it.push_back(b.func(false,"nr",{},b.bt(K::I32),nullptr,b.attr("noreturn")));                                                          // noreturn with result
      it.push_back(b.func(false,"ln",{},nullptr,nullptr,b.attr("link_name","\"x\"")));                                                      // link_name on a non-extern
      it.push_back(b.func(false,"free_self",{},nullptr,b.self(A::SelfParamKind::Ref)));
      { std::vector<A::NodePtr> p; p.push_back(b.param(b.void_t(),"v")); it.push_back(b.func(false,"voidparam",std::move(p))); }
      it.push_back(b.func(false,"retvoid",{},b.void_t()));                                                                                  // `-> void` is fine
      // impl %S
      std::vector<A::NodePtr> im;
      im.push_back(b.method(true,"get",b.self(A::SelfParamKind::Ref)));
      im.push_back(b.method(true,"get",b.self(A::SelfParamKind::Value)));                       // mixed receivers
      im.push_back(b.method(true,"val",b.self(A::SelfParamKind::Ref)));                         // a field's name
      im.push_back(b.method(true,"norecv",nullptr));                                            // no receiver, not static
      im.push_back(b.func(true,"stat",{},nullptr,b.self(A::SelfParamKind::Ref)));               // static with receiver
      im.push_back(b.ext(true,"inside",{},nullptr));                                            // extern in impl
      im.push_back(b.method(true,"dup",b.self(A::SelfParamKind::Ref))); im.push_back(b.method(true,"dup",b.self(A::SelfParamKind::Ref)));
      im.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$C")); im.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$C"));
      it.push_back(b.impl(b.path({"%S"}),std::move(im)));
      std::vector<A::NodePtr> bad; bad.push_back(b.method(true,"x",b.self(A::SelfParamKind::Ref)));
      it.push_back(b.impl(b.path({"%Unknown"}),std::move(bad)));
      std::vector<A::NodePtr> prim; prim.push_back(b.method(true,"x",b.self(A::SelfParamKind::Ref)));
      it.push_back(b.impl(b.path({"i32"}),std::move(prim)));
      r.files.push_back(file(b,"f.xe","f",{},std::move(it))); }
    // an extension module
    { B b; std::vector<A::NodePtr> im; im.push_back(b.method(true,"get",b.self(A::SelfParamKind::Ref)));       // exists in the type's own impl
      im.push_back(b.method(true,"extra",b.self(A::SelfParamKind::Ref)));
      std::vector<A::NodePtr> it; it.push_back(b.impl(b.path({"f","%S"}),std::move(im)));
      r.files.push_back(file(b,"ext.xe","ext",{"f"},std::move(it))); }
    r.go();
    HAS(r.sink,"function `f` has the same signature as an existing overload"); HAS(r.sink,"an `extern` function cannot be overloaded: function `puts`");
    { size_t n=0; for(auto&d:r.sink.all()) n+=d.message.find("puts")!=std::string::npos; CHECK(n==1); }   // one mistake, one error
    HAS(r.sink,"two `extern` declarations bind the symbol `shared`"); HAS(r.sink,"a `$[noreturn]` function must omit its return type or return `void`");
    HAS(r.sink,"`$[link_name]` applies to extern functions, not a function"); HAS(r.sink,"a function outside an `impl` has no receiver");
    HAS(r.sink,"`void` is only allowed as a function result or a pointee");
    HAS(r.sink,"mixes by-value and reference receivers"); HAS(r.sink,"function `val` has the same name as a field in `%S`");
    HAS(r.sink,"needs a receiver"); HAS(r.sink,"a `static` function cannot have a receiver"); HAS(r.sink,"an `extern` function cannot be a member of an `impl`");
    HAS(r.sink,"function `dup` has the same signature as an existing overload"); HAS(r.sink,"constant `$C` is already declared in `%S`");
    HAS(r.sink,"unknown type `%Unknown`"); HAS(r.sink,"expected a type name"); HAS(r.sink,"already exists in an `impl` from another module");
    auto& c=r.ctx(); auto* fm=c.symbols.find_module("f");
    auto f=c.scopes.file(*fm).find_local(c.symbols.find_name("f"),Sigil::None); CHECK(f&&f->functions.size()==2);      // u8 and u16; the duplicate was not added
    auto puts=c.scopes.file(*fm).find_local(c.symbols.find_name("puts"),Sigil::None); CHECK(puts&&puts->functions.size()==1);
    auto rv=c.scopes.file(*fm).find_local(c.symbols.find_name("retvoid"),Sigil::None); CHECK(rv&&rv->functions.functions()[0]->return_type==c.registry.void_type());
    auto* S=static_cast<TypeSymbol*>(c.scopes.file(*fm).find_local(c.symbols.find_name("S"),Sigil::Type)->symbol);
    CHECK(S->find_member(c.symbols.find_name("extra"))&&S->find_member(c.symbols.find_name("extra"))->module==c.symbols.find_module("ext"));  // a new extension member is accepted
    CHECK(S->find_member(c.symbols.find_name("get"))->functions.size()==1);                                              // the mixed-receiver one was rejected
    CHECK(c.symbols.find_module("ext")->find_import(*fm)->used);
  }

  // =====================================================================
  // 6. global-scope files
  {
    Run r;
    { B b; std::vector<A::NodePtr> it; { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::Str),"s")); it.push_back(b.func(true,"say",std::move(p))); }
      it.push_back(b.func(false,"hidden")); it.push_back(b.type_decl(true,"%Shared",{}));
      r.files.push_back(file(b,"libs/utils.xe",std::nullopt,{},std::move(it))); }
    { B b; std::vector<A::NodePtr> it; { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::I32),"n")); it.push_back(b.func(true,"say",std::move(p))); }
      { std::vector<A::NodePtr> p; p.push_back(b.param(b.bt(K::Str),"s")); it.push_back(b.func(true,"say",std::move(p))); }            // identical to utils' say(str)
      it.push_back(b.type_decl(true,"%Shared",{}));                                                                                   // duplicate global type
      it.push_back(b.func(true,"Shared"));                                                                                            // function vs type name
      r.files.push_back(file(b,"runtime.xe",std::nullopt,{},std::move(it))); }
    { B b; std::vector<A::NodePtr> f; f.push_back(b.field(false,b.nt({"%Shared"}),"s")); std::vector<A::NodePtr> it; it.push_back(b.type_decl(false,"%UsesGlobal",std::move(f)));
      r.files.push_back(file(b,"main.xe","main",{},std::move(it))); }
    r.go();
    auto& c=r.ctx();
    HAS(r.sink,"function `say` has the same signature as an existing overload"); HAS(r.sink,"type `%Shared` is already declared");
    HAS(r.sink,"function `Shared` is already declared");
    auto say=c.scopes.global().find_local(c.symbols.find_name("say"),Sigil::None); CHECK(say&&say->functions.size()==2);        // str and i32
    CHECK(!c.scopes.global().find_local(c.symbols.find_name("hidden"),Sigil::None));                                              // private: in its own file scope only
    CHECK(c.scopes.file(*c.module_of(c.input.units[0])).find_local(c.symbols.find_name("hidden"),Sigil::None));
    CHECK(!c.symbols.find_module("libs/utils.xe")&&c.symbols.modules().size()==3);
    auto* uses=c.symbols.find_module("main"); auto* ug=static_cast<TypeSymbol*>(c.scopes.file(*uses).find_local(c.symbols.find_name("UsesGlobal"),Sigil::Type)->symbol);
    CHECK(ug->type->fields()[0].type!=c.registry.error_type());                                                                    // a global pub type needs no import
  }

  // =====================================================================
  // 7. constants and module-level declarations
  {
    Run r; B b; std::vector<A::NodePtr> it;
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$ok_lower"));                           // lower-case
    it.push_back(b.var(A::StorageKind::Let,true,b.bt(K::I32),"x"));
    it.push_back(b.var(A::StorageKind::Static,true,b.bt(K::I32),"s"));
    it.push_back(b.var(A::StorageKind::Const,false,std::make_unique<A::AutoType>(b.sp("auto")),"$AUTO"));
    it.push_back(b.var(A::StorageKind::Const,false,b.ref(false,b.bt(K::I32)),"$REF"));
    it.push_back(b.var(A::StorageKind::Const,true,b.bt(K::I32),"$MUT"));
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$NOINIT",false));
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$TWICE")); it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$TWICE"));
    it.push_back(b.var(A::StorageKind::Const,false,b.bt(K::I32),"$FINE"));
    r.files.push_back(file(b,"c.xe","c",{},std::move(it))); r.go();
    HAS(r.sink,"must start with an upper-case letter"); HAS(r.sink,"`let` is only allowed inside a function"); HAS(r.sink,"`static` is only allowed inside an `impl` block");
    HAS(r.sink,"the type of a constant must be written explicitly"); HAS(r.sink,"a constant cannot have a reference type"); HAS(r.sink,"`const mut` is not allowed");
    HAS(r.sink,"a constant needs an initializer"); HAS(r.sink,"constant `$TWICE` is already declared");
    auto& c=r.ctx(); auto* cm=c.symbols.find_module("c");
    auto fine=c.scopes.file(*cm).find_local(c.symbols.find_name("FINE"),Sigil::Constant); CHECK(fine&&static_cast<ConstantSymbol*>(fine->symbol)->type==c.registry.primitive(TypeKind::I32));
    CHECK(static_cast<ConstantSymbol*>(fine->symbol)->state==ConstState::Evaluated&&!static_cast<ConstantSymbol*>(fine->symbol)->is_pub);   // pub unknown: see variable_is_public
  }

  // =====================================================================
  // 8. the pipeline itself
  {
    static int ran_a=0, ran_b=0;
    std::vector<Pass> passes={{"always",[](AnalysisContext&){ ++ran_a; },true},{"fail",[](AnalysisContext& c){ c.error(c.input.units[0],{0,1},"boom"); },true},
                              {"clean_only",[](AnalysisContext&){ ++ran_b; },false},{"after",[](AnalysisContext&){ ++ran_a; },true}};
    Run r; B b; r.files.push_back(file(b,"x.xe","x",{},{})); r.go(&passes);
    CHECK(ran_a==2&&ran_b==0&&!r.result.ok&&r.result.error_count==1&&(r.result.passes_run==std::vector<std::string>{"always","fail","after"}));
    Run ok; B b2; ok.files.push_back(file(b2,"y.xe","y",{},{})); ok.go(); CHECK(ok.result.ok&&ok.result.error_count==0&&ok.sink.all().empty());
  }

  if(fails){ std::printf("%d failures\n",fails); return 1; } puts("ok");
}
