#include "doctest.h"
#include "Fixture.h"

#include "LSP/IostreamHelpers.hpp"

TEST_SUITE_BEGIN("CallHierarchy");

static void checkPrepareLocalFunction(Fixture& fixture)
{
    auto [source, position] = sourceWithMarker(R"(
        local function tar|get(): number
            return 42
        end

        local function caller(): number
            return target()
        end

        print(caller())
    )");
    auto document = fixture.newDocument("main.luau", source);

    auto params = lsp::CallHierarchyPrepareParams{};
    params.textDocument = lsp::TextDocumentIdentifier{document};
    params.position = position;

    auto result = fixture.workspace.prepareCallHierarchy(params, nullptr);
    REQUIRE_EQ(result.size(), 1);
    CHECK_EQ(result[0].name, "target");
    CHECK_EQ(result[0].kind, lsp::SymbolKind::Function);
    CHECK_EQ(result[0].uri, document);
    CHECK_EQ(result[0].selectionRange.start, lsp::Position{1, 23});
    CHECK_EQ(result[0].selectionRange.end, lsp::Position{1, 29});
}

TEST_CASE_FIXTURE(Fixture, "prepare_call_hierarchy_on_local_function_declaration_old_solver")
{
    checkPrepareLocalFunction(*this);
}

TEST_CASE_FIXTURE(Fixture, "prepare_call_hierarchy_on_local_function_declaration_new_solver")
{
    ENABLE_NEW_SOLVER();
    checkPrepareLocalFunction(*this);
}

TEST_SUITE_END();
