#include "doctest.h"
#include "Fixture.h"
#include "RobloxTestConstants.h"
#include "Platform/RobloxPlatform.hpp"
#include "LSP/IostreamHelpers.hpp"
#include "Platform/StringRequireAutoImporter.hpp"

#include <algorithm>

static std::optional<lsp::CompletionItem> getItem(const std::vector<lsp::CompletionItem>& items, const std::string& label)
{
    for (const auto& item : items)
        if (item.label == label)
            return item;

    return std::nullopt;
}

static std::vector<lsp::CompletionItem> filterAutoImports(const std::vector<lsp::CompletionItem>& items, const std::string& moduleName = "")
{
    std::vector<lsp::CompletionItem> results;

    for (const auto& item : items)
    {
        if (item.kind == lsp::CompletionItemKind::Module)
            if (moduleName.empty() || item.label == moduleName)
                results.emplace_back(item);
    }

    std::sort(results.begin(), results.end(),
        [](const auto& a, const auto& b)
        {
            return a.detail < b.detail;
        });

    return results;
}

TEST_SUITE_BEGIN("AutoImports");

TEST_CASE("make_valid_variable_names")
{
    using namespace Luau::LanguageServer::AutoImports;
    CHECK_EQ(makeValidVariableName("react spring"), "react_spring");
    CHECK_EQ(makeValidVariableName("react-spring"), "react_spring");
    CHECK_EQ(makeValidVariableName("react@spring"), "react_spring");
}

TEST_CASE_FIXTURE(Fixture, "services_show_up_in_auto_import")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    auto serviceImport = getItem(result, "ReplicatedStorage");
    REQUIRE(serviceImport);

    CHECK_EQ(serviceImport->label, "ReplicatedStorage");
    CHECK_EQ(serviceImport->insertText, "ReplicatedStorage");
    CHECK_EQ(serviceImport->detail, "Auto-import");
    CHECK_EQ(serviceImport->kind, lsp::CompletionItemKind::Class);
    REQUIRE_EQ(serviceImport->additionalTextEdits.size(), 1);
    CHECK_EQ(serviceImport->additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(serviceImport->additionalTextEdits[0].range, lsp::Range{{0, 0}, {0, 0}});

    CHECK(getItem(result, "ServerScriptService"));
    CHECK(getItem(result, "Workspace"));
}

TEST_CASE_FIXTURE(Fixture, "services_do_not_show_up_in_autocomplete_if_imports_is_disabled")
{
    client->globalConfig.completion.imports.enabled = false;
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK_EQ(getItem(result, "ReplicatedStorage"), std::nullopt);
}

TEST_CASE_FIXTURE(Fixture, "services_do_not_show_up_in_autocomplete_if_suggest_services_is_disabled")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.suggestServices = false;
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK_EQ(getItem(result, "ReplicatedStorage"), std::nullopt);
}

TEST_CASE_FIXTURE(Fixture, "service_does_not_show_up_in_autocomplete_if_already_exists")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        local ReplicatedStorage = game:GetService("ReplicatedStorage")
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    // item will exist as variable import, but it shouldn't be an auto import
    auto item = getItem(result, "ReplicatedStorage");
    CHECK_NE(item->detail, "Auto-import");
    CHECK_EQ(item->additionalTextEdits.size(), 0);
}

TEST_CASE_FIXTURE(Fixture, "service_completion_reuses_a_visible_alias")
{
    client->globalConfig.completion.imports.enabled = true;
    std::string code;
    SUBCASE("module scope")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            local folder = Replicat|
        )";
    }
    SUBCASE("alias inside a function expression")
    {
        code = R"(
            local f = function()
                local RS = game:GetService("ReplicatedStorage")
                return Replicat|
            end
        )";
    }
    SUBCASE("same name in an earlier block")
    {
        code = R"(
            do local RS = game:GetService("Players") end
            local RS = game:GetService("ReplicatedStorage")
            local folder = Replicat|
        )";
    }

    SUBCASE("full name in a different scope")
    {
        code = R"(
            do local ReplicatedStorage = game:GetService("ReplicatedStorage") end
            local RS = game:GetService("ReplicatedStorage")
            local folder = Replicat|
        )";
    }
    SUBCASE("full name declared later")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            local folder = Replicat|
            local ReplicatedStorage = game:GetService("ReplicatedStorage")
        )";
    }
    SUBCASE("a write through the service still reads its alias")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            Replicat|.Name = "Storage"
        )";
    }
    auto [source, marker] = sourceWithMarker(code);
    auto uri = newDocument("foo.luau", source);
    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto item = getItem(workspace.completion(params, nullptr), "ReplicatedStorage");
    REQUIRE(item);
    CHECK_EQ(item->insertText, "RS");
    CHECK(item->additionalTextEdits.empty());
}

TEST_CASE_FIXTURE(Fixture, "service_completion_does_not_redirect_writes_or_duplicate_a_visible_name")
{
    client->globalConfig.completion.imports.enabled = true;
    std::string expression;
    SUBCASE("assignment")
    {
        expression = "Replicat| = nil";
    }
    SUBCASE("multiple assignment")
    {
        expression = "x, Replicat| = 1, nil";
    }
    SUBCASE("compound assignment")
    {
        expression = "Replicat| += 1";
    }
    SUBCASE("function declaration")
    {
        expression = "function Replicat|() end";
    }
    SUBCASE("full name already in scope")
    {
        expression = "local function f(ReplicatedStorage) return Replicat| end";
    }

    auto [source, marker] = sourceWithMarker("local RS = game:GetService(\"ReplicatedStorage\")\n" + expression);
    auto uri = newDocument("foo.luau", source);
    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK(std::none_of(result.begin(), result.end(),
        [](const auto& item)
        {
            return item.label == "ReplicatedStorage" && item.insertText == "RS";
        }));
}

TEST_CASE_FIXTURE(Fixture, "service_completion_ignores_unusable_aliases")
{
    client->globalConfig.completion.imports.enabled = true;
    std::string code;
    SUBCASE("out of scope")
    {
        code = R"(
            do local RS = game:GetService("ReplicatedStorage") end
            local folder = Replicat|
        )";
    }
    SUBCASE("shadowed at the end of an unfinished function")
    {
        code = R"(local RS = game:GetService("ReplicatedStorage")
            local function f(RS) return Replicat|)";
    }
    SUBCASE("written from a closure")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            local reset = function() RS = nil end
            local folder = Replicat|
        )";
    }
    SUBCASE("shadowed by a parameter")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            local function get(RS)
                return Replicat|
            end
        )";
    }
    SUBCASE("declared later")
    {
        code = R"(
            local folder = Replicat|
            local RS = game:GetService("ReplicatedStorage")
        )";
    }
    SUBCASE("reassigned")
    {
        code = R"(
            local RS = game:GetService("ReplicatedStorage")
            RS = nil
            local folder = Replicat|
        )";
    }
    SUBCASE("dynamic service name")
    {
        code = R"(
            local RS = game:GetService(name)
            local folder = Replicat|
        )";
    }

    auto [source, marker] = sourceWithMarker(code);
    auto uri = newDocument("foo.luau", source);
    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto item = getItem(workspace.completion(params, nullptr), "ReplicatedStorage");
    REQUIRE(item);
    CHECK_EQ(item->insertText, "ReplicatedStorage");
    CHECK_EQ(item->additionalTextEdits.size(), 1);
}

TEST_CASE_FIXTURE(Fixture, "service_does_not_show_up_in_autocomplete_if_not_in_includes_list")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.includedServices = {"ServerScriptService"};
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK(getItem(result, "ServerScriptService"));
    CHECK_FALSE(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "service_does_not_show_up_in_autocomplete_if_in_excludes_list")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.excludedServices = {"ServerScriptService"};
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK_FALSE(getItem(result, "ServerScriptService"));
    CHECK(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "service_auto_imports_are_inserted_alphabetically")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        local ServerScriptService = game:GetService("ServerScriptService")
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    auto beforeImport = getItem(result, "ReplicatedStorage");
    REQUIRE_EQ(beforeImport->additionalTextEdits.size(), 1);
    CHECK_EQ(beforeImport->additionalTextEdits[0].range, lsp::Range{{1, 0}, {1, 0}});

    auto afterImport = getItem(result, "Workspace");
    REQUIRE_EQ(afterImport->additionalTextEdits.size(), 1);
    CHECK_EQ(afterImport->additionalTextEdits[0].range, lsp::Range{{2, 0}, {2, 0}});
}

TEST_CASE_FIXTURE(Fixture, "service_auto_imports_are_inserted_after_hot_comments")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        --!strict
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    auto import = getItem(result, "ReplicatedStorage");
    REQUIRE(import);
    REQUIRE_EQ(import->additionalTextEdits.size(), 1);
    CHECK_EQ(import->additionalTextEdits[0].range, lsp::Range{{2, 0}, {2, 0}});
}

TEST_CASE_FIXTURE(Fixture, "module_script_shows_up_in_auto_imports")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Module");
    CHECK_EQ(imports[0].insertText, "Module");
    CHECK_EQ(imports[0].kind, lsp::CompletionItemKind::Module);

    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{0, 0}, {0, 0}});
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local Module = require(ReplicatedStorage.Folder.Module)\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].range, lsp::Range{{0, 0}, {0, 0}});
}

TEST_CASE_FIXTURE(Fixture, "module_script_does_not_show_up_in_autocomplete_if_imports_is_disabled")
{
    client->globalConfig.completion.imports.enabled = false;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_EQ(filterAutoImports(result, "Module").size(), 0);
}

TEST_CASE_FIXTURE(Fixture, "module_script_does_not_show_up_in_autocomplete_if_require_imports_is_disabled")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.suggestRequires = false;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_EQ(filterAutoImports(result, "Module").size(), 0);
}

TEST_CASE_FIXTURE(Fixture, "auto_import_reuses_service_if_already_defined")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        local ReplicatedStorage = game:GetService("ReplicatedStorage")
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Module = require(ReplicatedStorage.Folder.Module)\n");
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{2, 0}, {2, 0}});
}

TEST_CASE_FIXTURE(Fixture, "auto_import_separates_new_service_and_require_with_line")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.separateGroupsWithLine = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n\n");
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{0, 0}, {0, 0}});
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local Module = require(ReplicatedStorage.Folder.Module)\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].range, lsp::Range{{0, 0}, {0, 0}});
}

TEST_CASE_FIXTURE(Fixture, "auto_import_separates_existing_service_and_new_require_with_line")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.separateGroupsWithLine = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        local ReplicatedStorage = game:GetService("ReplicatedStorage")
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "\nlocal Module = require(ReplicatedStorage.Folder.Module)\n");
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{2, 0}, {2, 0}});
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_will_prefer_relative_over_absolute_import_for_sibling_modules")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["source.luau"]
                    },
                    {
                        "name": "SiblingModule",
                        "className": "ModuleScript"
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "SiblingModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "SiblingModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local SiblingModule = require(script.Parent.SiblingModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_will_force_absolute_import_depending_on_setting")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["source.luau"]
                    },
                    {
                        "name": "SiblingModule",
                        "className": "ModuleScript"
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "SiblingModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "SiblingModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local SiblingModule = require(ReplicatedStorage.SiblingModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_will_prefer_absolute_import_over_relative_import_for_further_away_modules")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["source.luau"]
                    },
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [
                            { "name": "OtherModule", "className": "ModuleScript" }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "OtherModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "OtherModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local OtherModule = require(ReplicatedStorage.Folder.OtherModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_will_force_relative_import_depending_on_setting")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysRelative;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["source.luau"]
                    },
                    {
                        "name": "Folder",
                        "className": "Folder",
                        "children": [
                            { "name": "OtherModule", "className": "ModuleScript" }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "OtherModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "OtherModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local OtherModule = require(script.Parent.Folder.OtherModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_of_modules_show_path_name")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Folder1",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    },
                    {
                        "name": "Folder2",
                        "className": "Folder",
                        "children": [{ "name": "Module", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 2);
    CHECK_EQ(imports[0].detail, "ReplicatedStorage.Folder1.Module");
    CHECK_EQ(imports[1].detail, "ReplicatedStorage.Folder2.Module");
    CHECK_EQ(imports[0].labelDetails->description, "ReplicatedStorage.Folder1.Module");
    CHECK_EQ(imports[1].labelDetails->description, "ReplicatedStorage.Folder2.Module");
}

TEST_CASE_FIXTURE(Fixture, "instance_auto_imports_creates_valid_identifier")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "react-spring",
                        "className": "ModuleScript",
                        "filePaths": ["module.luau"]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "react_spring");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local react_spring = require(ReplicatedStorage[\"react-spring\"])\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_handles_children_of_module")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["init.luau"],
                        "children": [
                            {
                                "name": "ChildModule",
                                "className": "ModuleScript"
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("init.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ChildModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "ChildModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ChildModule = require(script.ChildModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_handles_descendant_of_module")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["init.luau"],
                        "children": [
                            {
                                "name": "Folder",
                                "className": "Folder",
                                "children": [
                                    {
                                        "name": "DescendantModule",
                                        "className": "ModuleScript"
                                    }
                                ]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("init.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "DescendantModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "DescendantModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local DescendantModule = require(script.Folder.DescendantModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_handles_parent_of_module")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["init.luau"],
                        "children": [
                            {
                                "name": "ChildModule",
                                "className": "ModuleScript",
                                "filePaths": ["source.luau"]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Module");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Module = require(script.Parent)\n");
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_handles_ancestor_of_module")
{
    client->globalConfig.completion.imports.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["init.luau"],
                        "children": [
                            {
                                "name": "Folder",
                                "className": "Folder",
                                "children": [
                                    {
                                        "name": "DescendantModule",
                                        "className": "ModuleScript",
                                        "filePaths": ["source.luau"]
                                    }
                                ]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Module");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Module = require(script.Parent.Parent)\n");
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_requires_through_findfirstancestor_variable")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] },
                            {
                                "name": "X",
                                "className": "Folder",
                                "children": [{ "name": "Y", "className": "ModuleScript" }]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Y");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Y");
    // No service import is emitted - the anchor replaces it
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Y = require(Main.X.Y)\n");
    // Inserted after the anchor definition, not at the top of the file
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{1, 0}, {1, 0}});
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_requires_through_dotted_instance_variable")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            {
                                "name": "Nested",
                                "className": "Folder",
                                "children": [
                                    { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] }
                                ]
                            },
                            {
                                "name": "X",
                                "className": "Folder",
                                "children": [{ "name": "Y", "className": "ModuleScript" }]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    // `script.Parent.Parent` resolves to the PluginName folder (a known instance)
    auto [source, marker] = sourceWithMarker(R"(local Root = script.Parent.Parent

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Y");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Y");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Y = require(Root.X.Y)\n");
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_prefers_the_closest_anchor")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            {
                                "name": "SubFolder",
                                "className": "Folder",
                                "children": [
                                    { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] },
                                    { "name": "Target", "className": "ModuleScript" }
                                ]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")
local Sub = script:FindFirstAncestor("SubFolder")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Target");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Target");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    // The deeper anchor (Sub -> SubFolder) is chosen to produce the shortest require chain
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Target = require(Sub.Target)\n");
    // Inserted after the last anchor definition (line 2)
    CHECK_EQ(imports[0].additionalTextEdits[0].range, lsp::Range{{2, 0}, {2, 0}});
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_falls_back_to_auto_when_no_anchor_is_an_ancestor")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] }
                        ]
                    },
                    {
                        "name": "OtherFolder",
                        "className": "Folder",
                        "children": [{ "name": "OtherModule", "className": "ModuleScript" }]
                    }
                ]
            }
        ]
    }
    )");

    // OtherModule is not a descendant of the anchor, so we fall back to `auto` (service + absolute)
    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "OtherModule");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "OtherModule");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "local OtherModule = require(ReplicatedStorage.OtherFolder.OtherModule)\n");
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_separates_anchor_and_require_with_line")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    client->globalConfig.completion.imports.separateGroupsWithLine = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] },
                            {
                                "name": "X",
                                "className": "Folder",
                                "children": [{ "name": "Y", "className": "ModuleScript" }]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Y");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Y");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    // A blank line separates the anchor group from the inserted require
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "\nlocal Y = require(Main.X.Y)\n");
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_handles_non_identifier_path_segments")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "PluginName",
                        "className": "Folder",
                        "children": [
                            { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] },
                            {
                                "name": "X",
                                "className": "Folder",
                                "children": [{ "name": "Weird Name", "className": "ModuleScript" }]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Weird_Name");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Weird_Name");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Weird_Name = require(Main.X[\"Weird Name\"])\n");
}

TEST_CASE_FIXTURE(Fixture, "nearest_absolute_resolves_project_root_anchor")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::NearestAbsolute;
    // Non-DataModel (model) project - the root maps to `ProjectRoot`
    loadSourcemap(R"(
    {
        "name": "PluginName",
        "className": "Folder",
        "children": [
            { "name": "Main", "className": "ModuleScript", "filePaths": ["main.luau"] },
            {
                "name": "X",
                "className": "Folder",
                "children": [{ "name": "Y", "className": "ModuleScript" }]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(local Main = script:FindFirstAncestor("PluginName")

|)");

    auto uri = newDocument("main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Y");

    REQUIRE_EQ(imports.size(), 1);
    CHECK_EQ(imports[0].label, "Y");
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Y = require(Main.X.Y)\n");
}

using namespace Luau::LanguageServer::AutoImports;

static StringRequireAutoImporterContext createContext(Fixture* fixture, const Uri& uri, FindImportsVisitor* importsVisitor)
{
    auto moduleName = fixture->workspace.fileResolver.getModuleName(uri);
    auto sourceModule = fixture->workspace.frontend.getSourceModule(moduleName);
    auto textDocument = fixture->workspace.fileResolver.getTextDocument(uri);

    // Need to pass the visitor in so that it isn't destroyed after function ends
    importsVisitor->visit(sourceModule->root);

    StringRequireAutoImporterContext ctx{
        moduleName,
        Luau::NotNull(textDocument),
        defaultModuleVisitor(fixture->workspace.frontend),
        Luau::NotNull(&fixture->workspace),
        Luau::NotNull(&fixture->client->globalConfig.completion.imports),
        0,
        Luau::NotNull(importsVisitor),
    };

    return ctx;
}

TEST_CASE_FIXTURE(Fixture, "module_name_processed_for_label")
{
    CHECK_EQ(requireNameFromModuleName("foo.luau"), "foo");
    CHECK_EQ(requireNameFromModuleName("bar.lua"), "bar");
    CHECK_EQ(requireNameFromModuleName("a/b/c/baz.luau"), "baz");
}

TEST_CASE_FIXTURE(Fixture, "string_require_label_is_file_name")
{
    newDocument("foo.luau", "");
    newDocument("bar.lua", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", "");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 2);

    auto firstItem = getItem(items, "foo");
    REQUIRE(firstItem);
    CHECK_EQ(firstItem->label, "foo");
    CHECK_EQ(firstItem->additionalTextEdits.size(), 1);
    CHECK_EQ(firstItem->additionalTextEdits[0].newText, "local foo = require(\"./foo\")\n");

    auto secondItem = getItem(items, "bar");
    CHECK_EQ(secondItem->label, "bar");
    CHECK_EQ(secondItem->additionalTextEdits.size(), 1);
    CHECK_EQ(secondItem->additionalTextEdits[0].newText, "local bar = require(\"./bar\")\n");
    CHECK(getItem(items, "foo"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_does_not_include_source_module")
{
    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", "");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 0);
}

TEST_CASE_FIXTURE(Fixture, "string_require_does_not_include_modules_matching_globs")
{
    newDocument("library.luau", "");
    newDocument("library.spec.luau", "");
    newDocument("Packages/React.luau", "");
    newDocument("Packages/_Index/ReactLib.luau", "");

    client->globalConfig.completion.imports.ignoreGlobs = {"*.spec.luau", "**/_Index/**"};

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", "");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 2);
    CHECK(getItem(items, "library"));
    CHECK(getItem(items, "React"));

    CHECK_FALSE(getItem(items, "library.spec"));
    CHECK_FALSE(getItem(items, "ReactLib"));
}

TEST_CASE_FIXTURE(Fixture, "string_require_does_not_include_modules_that_are_already_required")
{
    newDocument("library.luau", "");
    newDocument("Packages/React.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", R"(
        local React = require("./Packages/React")
    )");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 1);
    CHECK(getItem(items, "library"));
    CHECK_FALSE(getItem(items, "React"));
}

TEST_CASE_FIXTURE(Fixture, "string_require_stops_suggesting_a_module_once_its_file_is_deleted")
{
    auto library = newDocument("library.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", "");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);
    REQUIRE(getItem(items, "library"));

    // Simulate the file being renamed / deleted on disk
    lsp::FileEvent event{library, lsp::FileChangeType::Deleted};
    workspace.onDidChangeWatchedFiles({event});

    items.clear();
    suggestStringRequires(ctx, items);
    CHECK_FALSE(getItem(items, "library"));
}

TEST_CASE_FIXTURE(Fixture, "string_require_uses_aliases")
{
    AliasMap aliases{};
    aliases["Packages"] = {Uri::file("Packages").fsPath(), "", "Packages"};
    auto style = ImportRequireStyle::Auto;

    auto from = Uri::file("project/user.luau");
    CHECK_EQ(computeRequirePath(from, Uri::file("Packages/React.luau"), aliases, style).first, "@Packages/React");
}

TEST_CASE_FIXTURE(Fixture, "dont_use_aliases_when_always_relative_specified")
{
    AliasMap aliases{};
    aliases["Packages"] = {Uri::file("Packages").fsPath(), "", "Packages"};
    auto style = ImportRequireStyle::AlwaysRelative;

    auto from = Uri::file("project/user.luau");
    CHECK_EQ(computeRequirePath(from, Uri::file("Packages/React.luau"), aliases, style).first, "../Packages/React");
}

TEST_CASE_FIXTURE(Fixture, "always_use_possible_aliases_when_always_absolute_specified")
{
    AliasMap aliases{};
    aliases["project"] = {Uri::file("project").fsPath(), "", "project"};
    auto style = ImportRequireStyle::AlwaysAbsolute;

    auto from = Uri::file("project/user.luau");
    CHECK_EQ(computeRequirePath(from, Uri::file("project/sibling.luau"), aliases, style).first, "@project/sibling");
    CHECK_EQ(computeRequirePath(from, Uri::file("project/directory/child.luau"), aliases, style).first, "@project/directory/child");
    CHECK_EQ(computeRequirePath(from, Uri::file("other/lib.luau"), aliases, style).first, "../other/lib");
}

TEST_CASE_FIXTURE(Fixture, "string_require_compute_best_alias")
{
    AliasMap aliases{};
    aliases["project"] = {Uri::file("project").fsPath(), "", "Project"};
    aliases["packages"] = {Uri::file("packages").fsPath(), "", "Packages"};
    aliases["nestedproject"] = {Uri::file("project/nested").fsPath(), "", "NestedProject"};

    CHECK_EQ(computeBestAliasedPath(Uri::file("project/user.luau"), aliases), "@Project/user");
    CHECK_EQ(computeBestAliasedPath(Uri::file("packages/React.luau"), aliases), "@Packages/React");
    CHECK_EQ(computeBestAliasedPath(Uri::file("packages/nested/library/React.luau"), aliases), "@Packages/nested/library/React");
    CHECK_EQ(computeBestAliasedPath(Uri::file("project/nested/lib.luau"), aliases), "@NestedProject/lib");
    CHECK_EQ(computeBestAliasedPath(Uri::file("random/test.luau"), aliases), std::nullopt);
}

TEST_CASE_FIXTURE(Fixture, "string_require_uses_best_alias_from_luaurc")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "ReplicatedStorage": "src/shared",
            "Modules": "src/shared/Modules",
        }
    })");

    client->globalConfig.completion.imports.enabled = true;

    switchToStandardPlatform();

    newDocument("src/shared/Modules/Module.luau", "return {}");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("src/client/file.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Module = require(\"@Modules/Module\")\n");
}

TEST_CASE_FIXTURE(Fixture, "string_require_includes_aliased_files_from_external_directory")
{
    TempDir library("include_aliases_external_lib");
    auto module = library.write_child("module.luau", R"(
        return {}
    )");

    auto luaurc = std::string(R"(
    {
        "aliases": {
            "library": "{filepath}"
        }
    }
    )");
    replace(luaurc, "{filepath}", library.path());
    loadLuaurc(luaurc);
    auto moduleName = workspace.fileResolver.getModuleName(Uri::file(module));

    client->globalConfig.index.enabled = true;

    client->globalConfig.completion.imports.enabled = true;
    switchToStandardPlatform();
    workspace.setupWithConfiguration(client->globalConfig);

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("src/client/file.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local module = require(\"@library/module\")\n");
}

TEST_CASE_FIXTURE(Fixture, "string_require_resolves_correctly_for_init_luau_file")
{
    AliasMap aliases{};
    auto style = ImportRequireStyle::Auto;

    auto from = Uri::file("project/code/init.luau");
    CHECK_EQ(computeRequirePath(from, Uri::file("project/code/sibling.luau"), aliases, style).first, "@self/sibling");
    CHECK_EQ(computeRequirePath(from, Uri::file("project/file.luau"), aliases, style).first, "./file");
}

TEST_CASE_FIXTURE(Fixture, "string_require_resolves_to_directory_that_contains_init_luau_file")
{
    AliasMap aliases{};
    auto style = ImportRequireStyle::Auto;

    auto from = Uri::file("project/file.luau");
    auto to = Uri::file("project/code/init.luau");

    CHECK_EQ(requireNameFromModuleName(workspace.fileResolver.getModuleName(to)), "code");
    CHECK_EQ(computeRequirePath(from, to, aliases, style).first, "./code");
}

TEST_CASE_FIXTURE(Fixture, "string_require_inserts_at_top_of_file")
{
    client->globalConfig.completion.imports.enabled = true;

    switchToStandardPlatform();

    newDocument("library.luau", "");

    auto [source, marker] = sourceWithMarker(R"(

        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].range.start.line, 0);
}

TEST_CASE_FIXTURE(Fixture, "string_require_inserts_after_hot_comments")
{
    client->globalConfig.completion.imports.enabled = true;

    switchToStandardPlatform();

    newDocument("library.luau", "");

    auto [source, marker] = sourceWithMarker(R"(
        --!strict

        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].range.start.line, 2);
}

TEST_CASE_FIXTURE(Fixture, "string_require_inserts_after_hot_comments_2")
{
    client->globalConfig.completion.imports.enabled = true;

    switchToStandardPlatform();

    newDocument("library.luau", "");

    auto [source, marker] = sourceWithMarker(R"(
        --!strict
        --!optimize 2

        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].range.start.line, 3);
}

TEST_CASE_FIXTURE(Fixture, "string_requires_are_inserted_lexicographically_1")
{
    newDocument("library.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", R"(
        local zebra = require("./zebra")
    )");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 1);
    auto item = getItem(items, "library");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].range.start.line, 1);
}

TEST_CASE_FIXTURE(Fixture, "string_requires_are_inserted_lexicographically_2")
{
    newDocument("library.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", R"(
        local alphabet = require("./alphabet")
    )");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 1);
    auto item = getItem(items, "library");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].range.start.line, 2);
}

TEST_CASE_FIXTURE(Fixture, "string_requires_are_inserted_lexicographically_3")
{
    newDocument("library.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", R"(
        local alphabet = require("./alphabet")
        local book = require("./book")
        local zebra = require("./zebra")
    )");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 1);
    auto item = getItem(items, "library");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].range.start.line, 3);
}

TEST_CASE_FIXTURE(Fixture, "relative_requires_are_inserted_after_aliases")
{
    auto astRoot = parse(R"(
        local React = require("@Packages/React")
    )");

    FindImportsVisitor importsVisitor;
    importsVisitor.visit(astRoot);

    auto insertedLineNumber = computeBestLineForRequire(importsVisitor, TextDocument({}, {}, {}, {}), "./alphabet", 0);

    CHECK_EQ(insertedLineNumber, 2);
}

TEST_CASE_FIXTURE(Fixture, "aliased_requires_are_inserted_before_relative_requires")
{
    auto astRoot = parse(R"(
        local alphabet = require("./alphabet")
    )");

    FindImportsVisitor importsVisitor;
    importsVisitor.visit(astRoot);

    auto insertedLineNumber = computeBestLineForRequire(importsVisitor, TextDocument({}, {}, {}, {}), "@Packages/React", 0);

    CHECK_EQ(insertedLineNumber, 0);
}

TEST_CASE_FIXTURE(Fixture, "string_require_imports_work_on_roblox_platform")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;

    newDocument("library.luau", "");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    auto item = getItem(imports, "library");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].newText, "local library = require(\"./library\")\n");
}

TEST_CASE_FIXTURE(Fixture, "string_requires_are_inserted_after_services")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;

    newDocument("alphabet.luau", "");

    auto [source, marker] = sourceWithMarker(R"(
        local ReplicatedStorage = game:GetService("ReplicatedStorage")

        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    auto item = getItem(imports, "alphabet");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].range.start.line, 2);
}

TEST_CASE_FIXTURE(Fixture, "auto_import_empty_require_statement")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;

    newDocument("alphabet.luau", "");

    auto [source, marker] = sourceWithMarker(R"(
        local Value = require()

        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result);

    REQUIRE_EQ(imports.size(), 1);
    auto item = getItem(imports, "alphabet");
    REQUIRE(item);
    REQUIRE_EQ(item->additionalTextEdits.size(), 1);
    CHECK_EQ(item->additionalTextEdits[0].range.start.line, 1);
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_shows_up_in_tables_before_equals_sign")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        create({
            |
        })
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_shows_up_in_tables_after_equals_sign")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        create({
            Key = |
        })
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_do_not_show_when_completion_property")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        local x = foo.ba|
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK_FALSE(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "auto_imports_do_not_show_when_indexing_variable_inside_table")
{
    client->globalConfig.completion.imports.enabled = true;
    auto [source, marker] = sourceWithMarker(R"(
        local foo = {}
        local x = {
            foo.|
        }
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    CHECK_FALSE(getItem(result, "ReplicatedStorage"));
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_sibling_uses_relative_path")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ModuleB");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ModuleB = require(\"./ModuleB\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_nested_uses_relative_path")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "DeepModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local DeepModule = require(\"./Nested/DeepModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_absolute_style_uses_game_alias")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysAbsolute;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ModuleB");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ModuleB = require(\"@game/ReplicatedStorage/Shared/ModuleB\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_cross_service_defaults_to_game_alias")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ServerModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ServerModule = require(\"@game/ServerScriptService/ServerModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_respects_always_relative_across_services")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysRelative;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ServerModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ServerModule = require(\"../../ServerScriptService/ServerModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_prefers_alias_over_game_path_for_cross_service")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "server": "src/server"
        }
    })");

    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ServerModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ServerModule = require(\"@server/ServerModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_prefers_alias_over_game_path_when_always_absolute")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "combat": "packages/combat"
        }
    })");

    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysAbsolute;
    loadSourcemap(SOURCEMAP_FOR_STRING_REQUIRES);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ModuleB");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ModuleB = require(\"@combat/ModuleB\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_alias_to_init_luau_uses_directory_path")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "pkg": "packages"
        }
    })");

    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(R"(
{
    "name": "Game",
    "className": "DataModel",
    "children": [
        {"name": "ReplicatedStorage", "className": "ReplicatedStorage", "children": [
            {"name": "ModuleA", "className": "ModuleScript", "filePaths": ["src/ModuleA.luau"]}
        ]},
        {"name": "ServerScriptService", "className": "ServerScriptService", "children": [
            {"name": "Test", "className": "ModuleScript", "filePaths": ["packages/Test/init.luau"]}
        ]}
    ]
}
)");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("src/ModuleA.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Test");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Test = require(\"@pkg/Test\")\n");

    // The inserted require resolves back to the init.luau module
    tempDir.write_child("packages/Test/init.luau", "return {}");
    Luau::ModuleInfo context{workspace.fileResolver.getModuleName(uri)};
    auto resolved = workspace.platform->resolveStringRequire(&context, "@pkg/Test", workspace.limits);
    REQUIRE(resolved);
    CHECK_EQ(resolved->name, "game/ServerScriptService/Test");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_alias_init_luau_edge_cases")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "pkg": "packages"
        }
    })");

    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysAbsolute;
    loadSourcemap(R"(
{
    "name": "Game",
    "className": "DataModel",
    "children": [
        {"name": "ReplicatedStorage", "className": "ReplicatedStorage", "children": [
            {"name": "Test", "className": "ModuleScript", "filePaths": ["packages/Test/init.luau"], "children": [
                {"name": "Helper", "className": "ModuleScript", "filePaths": ["packages/Test/Helper.luau"]}
            ]},
            {"name": "Outer", "className": "Folder", "children": [
                {"name": "Inner", "className": "ModuleScript", "filePaths": ["packages/Outer/Inner/init.luau"]}
            ]},
            {"name": "Legacy", "className": "ModuleScript", "filePaths": ["packages/Legacy/init.lua"]}
        ]},
        {"name": "ServerScriptService", "className": "ServerScriptService", "children": [
            {"name": "Main", "className": "ModuleScript", "filePaths": ["src/Main.luau"]}
        ]}
    ]
}
)");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("src/Main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    auto checkImport = [&](const std::string& name, const std::string& expected)
    {
        auto imports = filterAutoImports(result, name);
        REQUIRE_EQ(imports.size(), 1);
        REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
        CHECK_EQ(imports[0].additionalTextEdits[0].newText, expected);
    };

    // A non-init file inside the init.luau directory keeps its own filename
    checkImport("Helper", "local Helper = require(\"@pkg/Test/Helper\")\n");
    // A nested init.luau resolves to its own directory
    checkImport("Inner", "local Inner = require(\"@pkg/Outer/Inner\")\n");
    // init.lua is treated the same as init.luau
    checkImport("Legacy", "local Legacy = require(\"@pkg/Legacy\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_alias_pointing_at_init_luau_directory")
{
    loadLuaurc(R"(
    {
        "aliases": {
            "Test": "packages/Test"
        }
    })");

    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    client->globalConfig.completion.imports.requireStyle = ImportRequireStyle::AlwaysAbsolute;
    loadSourcemap(R"(
{
    "name": "Game",
    "className": "DataModel",
    "children": [
        {"name": "ReplicatedStorage", "className": "ReplicatedStorage", "children": [
            {"name": "Test", "className": "ModuleScript", "filePaths": ["packages/Test/init.luau"]}
        ]},
        {"name": "ServerScriptService", "className": "ServerScriptService", "children": [
            {"name": "Main", "className": "ModuleScript", "filePaths": ["src/Main.luau"]}
        ]}
    ]
}
)");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("src/Main.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Test");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Test = require(\"@Test\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_init_luau_uses_self_for_child")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Core",
                        "className": "ModuleScript",
                        "filePaths": ["packages/core/init.luau"],
                        "children": [
                            {"name": "ChildModule", "className": "ModuleScript", "filePaths": ["packages/core/ChildModule.luau"]}
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/init.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "ChildModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local ChildModule = require(\"@self/ChildModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_init_luau_uses_self_for_deep_child")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Core",
                        "className": "ModuleScript",
                        "filePaths": ["packages/core/init.luau"],
                        "children": [
                            {
                                "name": "Sub",
                                "className": "Folder",
                                "children": [
                                    {"name": "DeepModule", "className": "ModuleScript", "filePaths": ["packages/core/Sub/DeepModule.luau"]}
                                ]
                            }
                        ]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/init.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "DeepModule");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local DeepModule = require(\"@self/Sub/DeepModule\")\n");
}

TEST_CASE_FIXTURE(Fixture, "sourcemap_auto_import_init_luau_uses_relative_for_sibling")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Core",
                        "className": "ModuleScript",
                        "filePaths": ["packages/core/init.luau"]
                    },
                    {"name": "Sibling", "className": "ModuleScript", "filePaths": ["packages/sibling/Sibling.luau"]}
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("packages/core/init.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Sibling");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 1);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "local Sibling = require(\"./Sibling\")\n");
}

TEST_CASE_FIXTURE(Fixture, "service_auto_imports_use_const_when_configured")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.useConst = true;
    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("foo.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    auto serviceImport = getItem(result, "ReplicatedStorage");
    REQUIRE(serviceImport);
    REQUIRE_EQ(serviceImport->additionalTextEdits.size(), 1);
    CHECK_EQ(serviceImport->additionalTextEdits[0].newText, "const ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
}

TEST_CASE_FIXTURE(Fixture, "instance_require_uses_const_when_configured")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.useConst = true;
    loadSourcemap(R"(
    {
        "name": "Game",
        "className": "DataModel",
        "children": [
            {
                "name": "ReplicatedStorage",
                "className": "ReplicatedStorage",
                "children": [
                    {
                        "name": "Module",
                        "className": "ModuleScript",
                        "filePaths": ["module.luau"]
                    }
                ]
            }
        ]
    }
    )");

    auto [source, marker] = sourceWithMarker(R"(
        |
    )");

    auto uri = newDocument("source.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);
    auto imports = filterAutoImports(result, "Module");

    REQUIRE_EQ(imports.size(), 1);
    REQUIRE_EQ(imports[0].additionalTextEdits.size(), 2);
    CHECK_EQ(imports[0].additionalTextEdits[0].newText, "const ReplicatedStorage = game:GetService(\"ReplicatedStorage\")\n");
    CHECK_EQ(imports[0].additionalTextEdits[1].newText, "const Module = require(ReplicatedStorage.Module)\n");
}

TEST_CASE_FIXTURE(Fixture, "string_require_uses_const_when_configured")
{
    newDocument("foo.luau", "");

    client->globalConfig.completion.imports.useConst = true;

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", "");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    REQUIRE_EQ(items.size(), 1);
    auto fooItem = getItem(items, "foo");
    REQUIRE(fooItem);
    CHECK_EQ(fooItem->additionalTextEdits[0].newText, "const foo = require(\"./foo\")\n");
}

TEST_CASE_FIXTURE(Fixture, "const_require_is_not_duplicated_when_already_imported")
{
    newDocument("library.luau", "");

    FindImportsVisitor visitor;
    auto user = newDocument("user.luau", R"(
        const library = require("./library")
    )");
    auto ctx = createContext(this, user, &visitor);

    std::vector<lsp::CompletionItem> items;
    suggestStringRequires(ctx, items);

    CHECK_EQ(items.size(), 0);
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_client_cannot_see_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("client/ClientModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_FALSE(getItem(result, "ServerModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_server_cannot_see_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("server/ServerModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_FALSE(getItem(result, "ClientModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_shared_can_see_all")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("shared/SharedModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "ClientModule"));
    CHECK(getItem(result, "ServerModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_localscript_acts_as_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("workspace/MyLocalScript.client.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ClientModule"));
    CHECK(getItem(result, "GuiModule"));

    CHECK_FALSE(getItem(result, "ServerModule"));
    CHECK_FALSE(getItem(result, "ServerStorageModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_script_acts_as_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("workspace/MyServerScript.server.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ServerModule"));
    CHECK(getItem(result, "ServerStorageModule"));

    CHECK_FALSE(getItem(result, "ClientModule"));
    CHECK_FALSE(getItem(result, "GuiModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_client_can_see_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("client/ClientModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "GuiModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_server_can_see_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("server/ServerModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "ServerStorageModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_client_cannot_see_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("client/ClientModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_FALSE(getItem(result, "ServerModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_server_cannot_see_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("server/ServerModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK_FALSE(getItem(result, "ClientModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_shared_can_see_all")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("shared/SharedModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "ClientModule"));
    CHECK(getItem(result, "ServerModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_localscript_acts_as_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("workspace/MyLocalScript.client.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ClientModule"));
    CHECK(getItem(result, "GuiModule"));

    CHECK_FALSE(getItem(result, "ServerModule"));
    CHECK_FALSE(getItem(result, "ServerStorageModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_script_acts_as_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("workspace/MyServerScript.server.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ServerModule"));
    CHECK(getItem(result, "ServerStorageModule"));

    CHECK_FALSE(getItem(result, "ClientModule"));
    CHECK_FALSE(getItem(result, "GuiModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_client_can_see_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("client/ClientModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "GuiModule"));
    CHECK(getItem(result, "SharedModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_server_can_see_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_SERVER_CLIENT_BOUNDARY_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("server/ServerModule.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "ServerStorageModule"));
    CHECK(getItem(result, "SharedModule"));
}


TEST_CASE_FIXTURE(Fixture, "instance_requires_run_context_client_script_acts_as_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_RUN_CONTEXT_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("features/main.client.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ClientModule"));

    CHECK_FALSE(getItem(result, "ServerModule"));
}

TEST_CASE_FIXTURE(Fixture, "instance_requires_run_context_server_script_acts_as_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = false;
    loadSourcemap(SOURCEMAP_FOR_RUN_CONTEXT_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("features/boot.server.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ServerModule"));

    CHECK_FALSE(getItem(result, "ClientModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_run_context_client_script_acts_as_client")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_RUN_CONTEXT_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("features/main.client.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ClientModule"));

    CHECK_FALSE(getItem(result, "ServerModule"));
}

TEST_CASE_FIXTURE(Fixture, "string_requires_run_context_server_script_acts_as_server")
{
    client->globalConfig.completion.imports.enabled = true;
    client->globalConfig.completion.imports.stringRequires.enabled = true;
    loadSourcemap(SOURCEMAP_FOR_RUN_CONTEXT_AUTO_IMPORTS);

    auto [source, marker] = sourceWithMarker(R"(|)");
    auto uri = newDocument("features/boot.server.luau", source);

    lsp::CompletionParams params;
    params.textDocument = lsp::TextDocumentIdentifier{uri};
    params.position = marker;

    auto result = workspace.completion(params, nullptr);

    CHECK(getItem(result, "SharedModule"));
    CHECK(getItem(result, "ServerModule"));

    CHECK_FALSE(getItem(result, "ClientModule"));
}

TEST_SUITE_END();
