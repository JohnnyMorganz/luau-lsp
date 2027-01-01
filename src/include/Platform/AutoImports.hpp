#pragma once

#include <algorithm>
#include <string>
#include <tuple>
#include <vector>
#include <map>

#include "Luau/Ast.h"
#include "Luau/Frontend.h"
#include "LSP/Completion.hpp"
#include "LSP/LuauExt.hpp"
#include "LSP/TextDocument.hpp"
#include "LSP/Utils.hpp"

class WorkspaceFolder;

namespace Luau::LanguageServer::AutoImports
{

/// Compute the line number after which hot comments end (for import placement)
size_t computeHotCommentsLineNumber(const Luau::SourceModule& sourceModule);

struct FindImportsVisitor : public Luau::AstVisitor
{
private:
    std::optional<size_t> previousRequireLine = std::nullopt;

public:
    std::optional<size_t> firstRequireLine = std::nullopt;
    std::vector<std::map<std::string, Luau::AstStatLocal*>> requiresMap{{}};

    virtual bool handleLocal(Luau::AstStatLocal* local, Luau::AstLocal* localName, Luau::AstExpr* expr, unsigned int startLine, unsigned int endLine)
    {
        return false;
    }

    [[nodiscard]] virtual size_t getMinimumRequireLine() const
    {
        return 0;
    }

    [[nodiscard]] virtual bool shouldPrependNewline(size_t lineNumber) const
    {
        return false;
    }

    bool containsRequire(const std::string& module) const;
    bool visit(Luau::AstStatLocal* local) override;
    bool visit(Luau::AstStatBlock* block) override;
};

std::string makeValidVariableName(std::string name);
inline const char* declarationKeyword(bool useConst)
{
    return useConst ? "const " : "local ";
}
lsp::TextEdit createRequireTextEdit(
    const std::string& name, const std::string& path, size_t lineNumber, bool prependNewline = false, bool useConst = false);
lsp::CompletionItem createSuggestRequire(const std::string& name, const std::vector<lsp::TextEdit>& textEdits, const std::string& sortText,
    const std::string& path, const std::string& requirePath);

/// The number of steps needed to walk from one module to another through their common ancestor
size_t computeModuleDistance(const Luau::ModuleName& from, const Luau::ModuleName& to);

/// Updates the sort text of modules sharing the same name, so that the module closest to `from` is suggested first
template<typename RequireResult>
void prioritiseClosestModules(std::vector<RequireResult>& results, const Luau::ModuleName& from)
{
    std::map<std::string, std::vector<RequireResult*>> resultsByName;
    for (auto& result : results)
        resultsByName[result.variableName].push_back(&result);

    for (const auto& [_, sameName] : resultsByName)
    {
        if (sameName.size() == 1)
            continue;

        std::vector<std::pair<size_t, RequireResult*>> candidates;
        candidates.reserve(sameName.size());
        for (auto* result : sameName)
            candidates.emplace_back(computeModuleDistance(from, result->moduleName), result);

        std::sort(candidates.begin(), candidates.end(),
            [](const auto& a, const auto& b)
            {
                return std::tie(a.first, a.second->sortText, a.second->moduleName) < std::tie(b.first, b.second->sortText, b.second->moduleName);
            });

        // The closest module keeps its sort text. Clients compare sort texts as strings, so the ranks are padded
        for (size_t rank = 1; rank < candidates.size(); rank++)
        {
            auto suffix = std::to_string(rank);
            suffix.insert(0, suffix.size() < 5 ? 5 - suffix.size() : 0, '0');
            candidates[rank].second->sortText = SortText::AutoImportsFurtherAway + suffix;
        }
    }
}

size_t computeMinimumLineNumberForRequire(const FindImportsVisitor& importsVisitor, size_t hotCommentsLineNumber);
size_t computeBestLineForRequire(
    const FindImportsVisitor& importsVisitor, const TextDocument& textDocument, const std::string& require, size_t minimumLineNumber);
} // namespace Luau::LanguageServer::AutoImports