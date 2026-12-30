#include "Platform/AutoImports.hpp"
#include "LSP/Workspace.hpp"

namespace Luau::LanguageServer::AutoImports
{

size_t computeHotCommentsLineNumber(const Luau::SourceModule& sourceModule)
{
    size_t hotCommentsLineNumber = 0;
    for (const auto& hotComment : sourceModule.hotcomments)
    {
        if (!hotComment.header)
            continue;
        if (hotComment.location.begin.line >= hotCommentsLineNumber)
            hotCommentsLineNumber = hotComment.location.begin.line + 1U;
    }
    return hotCommentsLineNumber;
}

bool FindImportsVisitor::containsRequire(const std::string& module) const
{
    for (const auto& map : requiresMap)
        if (contains(map, module))
            return true;
    return false;
}

bool FindImportsVisitor::visit(Luau::AstStatLocal* local)
{
    if (local->vars.size != 1 || local->values.size != 1)
        return false;

    auto localName = local->vars.data[0];
    auto expr = local->values.data[0];

    if (!localName || !expr)
        return false;

    auto startLine = local->location.begin.line;
    auto endLine = local->location.end.line;

    if (handleLocal(local, localName, expr, startLine, endLine))
        return false;

    if (isRequire(expr))
    {
        firstRequireLine = !firstRequireLine.has_value() || firstRequireLine.value() >= startLine ? startLine : firstRequireLine.value();

        // If the requires are too many lines away, treat it as a new group
        if (previousRequireLine && startLine - previousRequireLine.value() > 1)
            requiresMap.emplace_back(); // Construct a new group

        requiresMap.back().emplace(std::string(localName->name.value), local);
        previousRequireLine = endLine;
    }

    return false;
}

bool FindImportsVisitor::visit(Luau::AstStatBlock* block)
{
    for (Luau::AstStat* stat : block->body)
    {
        stat->visit(this);
    }

    return false;
}

std::string makeValidVariableName(std::string name)
{
    size_t pos = 0;
    while ((pos = name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ01234567890_", pos)) != std::string::npos)
    {
        name.replace(pos, 1, "_");
    }
    return name;
}

lsp::TextEdit createRequireTextEdit(const std::string& name, const std::string& path, size_t lineNumber, bool prependNewline, bool useConst)
{
    auto range = lsp::Range{{lineNumber, 0}, {lineNumber, 0}};
    auto importText = std::string(declarationKeyword(useConst)) + name + " = require(" + path + ")\n";
    if (prependNewline)
        importText = "\n" + importText;
    return {range, importText};
}

lsp::CompletionItem createSuggestRequire(const std::string& name, const std::vector<lsp::TextEdit>& textEdits, const std::string& sortText,
    const std::string& path, const std::string& requirePath)
{
    std::string documentation;
    for (const auto& edit : textEdits)
        documentation += edit.newText;

    lsp::CompletionItem item;
    item.label = name;
    item.labelDetails = {std::nullopt, requirePath};
    item.kind = lsp::CompletionItemKind::Module;
    item.detail = requirePath;
    item.documentation = {lsp::MarkupKind::Markdown, codeBlock("luau", documentation) + "\n\n" + path};
    item.insertText = name;
    item.sortText = sortText;

    item.additionalTextEdits = textEdits;

    return item;
}

static std::vector<std::string_view> splitModulePath(std::string_view path)
{
#ifdef _WIN32
    const char* separators = "\\/";
#else
    const char* separators = "/";
#endif

    std::vector<std::string_view> parts;
    while (true)
    {
        auto end = path.find_first_of(separators);
        parts.push_back(path.substr(0, end));
        if (end == std::string_view::npos)
            return parts;
        path.remove_prefix(end + 1);
    }
}

size_t computeModuleDistance(const Luau::ModuleName& from, const Luau::ModuleName& to)
{
    // `Module/init.luau` represents `Module`
    auto fromPath = isInitLuauFile(Uri::file(from)) ? getParentPath(from).value_or(from) : from;
    auto toPath = isInitLuauFile(Uri::file(to)) ? getParentPath(to).value_or(to) : to;

    auto fromParts = splitModulePath(fromPath);
    auto toParts = splitModulePath(toPath);

    size_t common = 0;
    while (common < fromParts.size() && common < toParts.size() && fromParts[common] == toParts[common])
        common++;

    return (fromParts.size() - common) + (toParts.size() - common);
}

size_t computeMinimumLineNumberForRequire(const FindImportsVisitor& importsVisitor, size_t hotCommentsLineNumber)
{
    size_t minimumLineNumber = hotCommentsLineNumber;
    size_t visitorMinimumLine = importsVisitor.getMinimumRequireLine();

    if (visitorMinimumLine > minimumLineNumber)
        minimumLineNumber = visitorMinimumLine;

    if (importsVisitor.firstRequireLine)
        minimumLineNumber = *importsVisitor.firstRequireLine >= minimumLineNumber ? (*importsVisitor.firstRequireLine) : minimumLineNumber;
    return minimumLineNumber;
}

static size_t getLengthEqual(const std::string_view& a, const std::string_view& b)
{
    size_t i = 0;
    for (; i < a.size() && i < b.size(); ++i)
    {
        if (a[i] != b[i])
            break;
    }
    return i;
}

size_t computeBestLineForRequire(
    const FindImportsVisitor& importsVisitor, const TextDocument& textDocument, const std::string& require, size_t minimumLineNumber)
{
    size_t lineNumber = minimumLineNumber;
    size_t bestLength = 0;
    for (auto& group : importsVisitor.requiresMap)
    {
        for (auto& [_, stat] : group)
        {
            auto line = stat->location.end.line;

            // HACK: We read the text of the require argument to sort the lines
            // Note: requires may be in the form `require(path) :: any`, so we need to handle that too
            auto* call = stat->values.data[0]->as<Luau::AstExprCall>();
            if (auto assertion = stat->values.data[0]->as<Luau::AstExprTypeAssertion>())
                call = assertion->expr->as<Luau::AstExprCall>();
            if (!call || call->args.size != 1)
                continue;

            std::string argText;
            if (const auto stringContents = call->args.data[0]->as<Luau::AstExprConstantString>())
                argText = std::string(stringContents->value.data, stringContents->value.size);
            else
            {
                auto location = call->args.data[0]->location;
                auto range = lsp::Range{{location.begin.line, location.begin.column}, {location.end.line, location.end.column}};
                argText = textDocument.getText(range);
            }
            auto length = getLengthEqual(argText, require);

            // Force relative requires below aliased requires
            if (length == 0 && Luau::startsWith(argText, "@") && !Luau::startsWith(require, "@"))
                lineNumber = line + 1;
            else if (length > bestLength && argText < require && line >= lineNumber)
                lineNumber = line + 1;
        }
    }

    return lineNumber;
}
} // namespace Luau::LanguageServer::AutoImports