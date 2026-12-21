#include "doctest.h"
#include "Fixture.h"
#include "LSP/LanguageServer.hpp"

TEST_SUITE_BEGIN("OnTypeFormatting");

static lsp::DocumentOnTypeFormattingResult processOnTypeFormatting(Fixture* fixture, const std::string& source, const lsp::Position& position)
{
    auto uri = fixture->newDocument("foo.luau", source);

    lsp::DocumentOnTypeFormattingParams params;
    params.textDocument.uri = uri;
    params.position = position;
    params.ch = source.at(position.character);
    params.options = {4, true};

    return fixture->workspace.onTypeFormatting(params);
}

/// Simulates typing in an editor: `before` is the last version of the document that was parsed, and `after` is sent as a change just before formatting
static lsp::DocumentOnTypeFormattingResult processOnTypeFormattingAfterEdit(
    Fixture* fixture, const std::string& before, const std::string& after, const lsp::Position& position)
{
    // Editors using pull-based diagnostics do not trigger a re-parse when the document changes
    fixture->client->capabilities.textDocument = lsp::TextDocumentClientCapabilities{};
    fixture->client->capabilities.textDocument->diagnostic = lsp::DiagnosticClientCapabilities{};

    auto uri = fixture->newDocument("foo.luau", before);
    fixture->updateDocument(uri, after);

    lsp::DocumentOnTypeFormattingParams params;
    params.textDocument.uri = uri;
    params.position = position;
    params.ch = "{";
    params.options = {4, true};

    return fixture->workspace.onTypeFormatting(params);
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_disabled_by_default")
{
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa {|")
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_quotes")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa {|")
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 2);

    CHECK_EQ(edits->at(0).newText, "`");
    CHECK_EQ(edits->at(1).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {`)
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_quotes_in_unfinished_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_single_quoted_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print('aaa {|')
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 2);

    CHECK_EQ(edits->at(0).newText, "`");
    CHECK_EQ(edits->at(1).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {`)
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_unfinished_single_quoted_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print('aaa {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_handles_escaped_quote_in_unfinished_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa \"bbb {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa \"bbb {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_ignores_backtick_content")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aa`a {|")
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_ignores_backtick_content_in_unfinished_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aa`a {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_ignores_backtick_before_quote_in_unfinished_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print(`" {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_ignores_string_before_bracket")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa" {|)
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_handles_multiple_strings_in_line")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        x = "foo"; y = "bar {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        x = "foo"; y = `bar {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_handles_mixed_quotes_in_line")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        x = "foo"; y = 'bar {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        x = "foo"; y = `bar {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_handles_backtick_string_and_string_in_line")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        x = `foo`; y = "bar {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        x = `foo`; y = `bar {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_ignores_string_after_unfinished_backtick")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        x = `foo "bar {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(!edits.has_value());
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_handles_quote_after_another_unclosed_quote")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        x = 'foo "bar {|
    )");

    auto edits = processOnTypeFormatting(this, source, marker);
    REQUIRE(edits.has_value());
    REQUIRE(edits->size() == 1);
    CHECK_EQ(edits->at(0).newText, "`");

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        x = `foo "bar {
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_quotes_when_typing_at_end_of_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa {|}")
    )");

    auto edits = processOnTypeFormattingAfterEdit(this, R"(
        print("aaa ")
    )",
        source, marker);
    REQUIRE(edits.has_value());

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {}`)
    )");
}

TEST_CASE_FIXTURE(Fixture, "on_type_formatting_converts_both_quotes_when_typing_in_middle_of_string")
{
    client->globalConfig.format.convertQuotes = true;
    auto [source, marker] = sourceWithMarker(R"(
        print("aaa {|} bbb")
    )");

    auto edits = processOnTypeFormattingAfterEdit(this, R"(
        print("aaa  bbb")
    )",
        source, marker);
    REQUIRE(edits.has_value());

    CHECK_EQ(applyEdit(source, edits.value()), R"(
        print(`aaa {} bbb`)
    )");
}

TEST_SUITE_END();
