#include "semantic/typed_ast/dump.h"
#include "semantic/typed_ast/verify.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace xenon::semantic::tests {
namespace {

namespace tast = xenon::semantic::tast;

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void test_dump_and_verify_widening_expression() {
    TypeRegistry types;
    const Type* u8 = types.primitive(TypeKind::U8);
    const Type* u16 = types.primitive(TypeKind::U16);

    auto function = std::make_unique<tast::Function>();
    function->module = "main";
    function->name = "sum";
    function->return_type = u16;
    tast::Local* a = function->add_local("a", u8, false, true);
    tast::Local* total = function->add_local("total", u16, false, false);

    const Conversion widening = implicit_conversion(u8, u16);
    require(widening.kind == ConversionKind::Widening, "u8 to u16 was not a widening conversion");

    tast::ExprPtr addition = tast::make<tast::Binary>(
        source::Span{}, u8, tast::BinaryOp::Add,
        tast::make<tast::LocalRef>(source::Span{}, a),
        tast::make<tast::Const>(source::Span{},
            ConstValue::of_integer(u8, IntValue::from_u64(1))));
    tast::ExprPtr initializer = tast::make<tast::Convert>(
        source::Span{}, u16, widening, std::move(addition));

    tast::BlockBuilder body(source::Span{});
    body.add(tast::make<tast::Let>(source::Span{}, total, std::move(initializer)));
    body.add(tast::make<tast::Return>(
        source::Span{}, tast::make<tast::LocalRef>(source::Span{}, total)));
    function->set_body(body.finish());

    tast::Program program;
    program.add_function(std::move(function));

    require(tast::verify(program).empty(), "valid widening expression failed typed-AST verification");

    const std::string expected =
        "func main.sum(a:u8) -> u16\n"
        "  let total:u16 = (convert:u16 widening (add:u8 (local a:u8) (const 1:u8)))\n"
        "  return (local total:u16)\n";
    require(tast::dump(program) == expected, "typed-AST dump did not match the expected tree");
}

void test_verify_rejects_assignment_to_immutable_local() {
    TypeRegistry types;
    const Type* i32 = types.primitive(TypeKind::I32);

    auto function = std::make_unique<tast::Function>();
    function->module = "main";
    function->name = "invalid";
    function->return_type = types.void_type();
    tast::Local* value = function->add_local("value", i32, false, false);

    tast::BlockBuilder body(source::Span{});
    body.add(tast::make<tast::Let>(
        source::Span{}, value,
        tast::make<tast::Const>(source::Span{},
            ConstValue::of_integer(i32, IntValue::from_u64(0)))));
    body.add(tast::make<tast::Assign>(
        source::Span{}, std::nullopt,
        tast::make<tast::LocalRef>(source::Span{}, value),
        tast::make<tast::Const>(source::Span{},
            ConstValue::of_integer(i32, IntValue::from_u64(1)))));
    function->set_body(body.finish());

    const std::vector<tast::VerifyIssue> issues = tast::verify(*function);
    bool found_immutable_assignment = false;
    for (const tast::VerifyIssue& issue : issues) {
        if (issue.message == "assignment to a non-mutable place") {
            found_immutable_assignment = true;
            break;
        }
    }
    require(found_immutable_assignment, "verifier accepted assignment to an immutable local");
}

bool run(std::string_view name, void (*test)()) {
    try {
        test();
        std::cout << "[pass] " << name << '\n';
        return true;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << name << ": " << error.what() << '\n';
        return false;
    }
}

} // namespace
} // namespace xenon::semantic::tests

int main() {
    using namespace xenon::semantic::tests;
    const bool dump_and_verify = run("dump and verify widening expression",
                                     test_dump_and_verify_widening_expression);
    const bool invalid_assignment = run("reject immutable assignment",
                                        test_verify_rejects_assignment_to_immutable_local);
    const bool passed = dump_and_verify && invalid_assignment;
    if (!passed) return 1;
    std::cout << "All Xenon typed-AST tests passed.\n";
    return 0;
}
