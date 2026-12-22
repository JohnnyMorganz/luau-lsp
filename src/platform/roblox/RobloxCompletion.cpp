#include "Platform/RobloxPlatform.hpp"

#include "Luau/TimeTrace.h"
#include "LuauFileUtils.hpp"

#include "LSP/Completion.hpp"

#include "Platform/AutoImports.hpp"
#include "Platform/InstanceRequireAutoImporter.hpp"
#include "Platform/StringRequireAutoImporter.hpp"

#include <algorithm>

LUAU_FASTFLAG(LuauSolverV2)

static constexpr const char* COMMON_SERVICES[] = {
    "Players",
    "ReplicatedStorage",
    "ServerStorage",
    "MessagingService",
    "TeleportService",
    "HttpService",
    "CollectionService",
    "DataStoreService",
    "ContextActionService",
    "UserInputService",
    "Teams",
    "Chat",
    "TextService",
    "TextChatService",
    "GamepadService",
    "VoiceChatService",
};

static constexpr const char* COMMON_INSTANCE_PROPERTIES[] = {
    "Parent",
    "Name",
    // Methods
    "FindFirstChild",
    "IsA",
    "Destroy",
    "GetAttribute",
    "GetChildren",
    "GetDescendants",
    "WaitForChild",
    "Clone",
    "SetAttribute",
};

static constexpr const char* COMMON_SERVICE_PROVIDER_PROPERTIES[] = {
    "GetService",
};

static lsp::CompletionItem createSuggestService(const std::string& service, size_t lineNumber, bool appendNewline = false, bool useConst = false)
{
    auto textEdit = Luau::LanguageServer::AutoImports::createServiceTextEdit(service, lineNumber, appendNewline, useConst);

    lsp::CompletionItem item;
    item.label = service;
    item.kind = lsp::CompletionItemKind::Class;
    item.detail = "Auto-import";
    item.documentation = {lsp::MarkupKind::Markdown, codeBlock("luau", textEdit.newText)};
    item.insertText = service;
    item.sortText = SortText::AutoImports;

    item.additionalTextEdits.emplace_back(textEdit);

    return item;
}

std::optional<Luau::AutocompleteEntryMap> RobloxPlatform::completionCallback(
    const std::string& tag, std::optional<const Luau::ExternType*> ctx, std::optional<std::string> contents, const Luau::ModuleName& moduleName)
{
    if (auto parentResult = LSPPlatform::completionCallback(tag, ctx, contents, moduleName))
        return parentResult;

    std::optional<RobloxDefinitionsFileMetadata> metadata = workspaceFolder->definitionsFileMetadata;

    if (tag == "ClassNames")
    {
        if (auto instanceType = workspaceFolder->frontend.globals.globalScope->lookupType("Instance"))
        {
            if (auto* ctv = Luau::get<Luau::ExternType>(instanceType->type))
            {
                Luau::AutocompleteEntryMap result;
                for (auto& [_, ty] : workspaceFolder->frontend.globals.globalScope->exportedTypeBindings)
                {
                    if (auto* c = Luau::get<Luau::ExternType>(ty.type))
                    {
                        // Check if the ctv is a subclass of instance
                        if (Luau::isSubclass(c, ctv))

                            result.insert_or_assign(
                                c->name, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String,
                                             workspaceFolder->frontend.builtinTypes->stringType, false, false, Luau::TypeCorrectKind::Correct});
                    }
                }

                return result;
            }
        }
    }
    else if (tag == "Properties")
    {
        if (ctx && ctx.value())
        {
            Luau::AutocompleteEntryMap result;
            auto ctv = ctx.value();
            while (ctv)
            {
                for (auto& [propName, prop] : ctv->props)
                {
                    // Don't include functions or events
                    LUAU_ASSERT(prop.readTy);
                    auto ty = Luau::follow(*prop.readTy);
                    if (Luau::get<Luau::FunctionType>(ty) || Luau::isOverloadedFunction(ty))
                        continue;
                    else if (auto ttv = Luau::get<Luau::TableType>(ty); ttv && ttv->name && ttv->name.value() == "RBXScriptSignal")
                        continue;
                    else if (Luau::hasTag(prop, kSourcemapGeneratedTag))
                        continue;

                    result.insert_or_assign(
                        propName, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String, workspaceFolder->frontend.builtinTypes->stringType,
                                      false, false, Luau::TypeCorrectKind::Correct});
                }
                if (ctv->parent)
                    ctv = Luau::get<Luau::ExternType>(*ctv->parent);
                else
                    break;
            }
            return result;
        }
    }
    else if (tag == "Children")
    {
        if (auto ctv = ctx.value())
        {
            Luau::AutocompleteEntryMap result;
            for (auto& [propName, prop] : ctv->props)
            {
                if (Luau::hasTag(prop, kSourcemapGeneratedTag) &&
                    !(prop.readTy && (Luau::is<Luau::FunctionType>(*prop.readTy) || Luau::isOverloadedFunction(*prop.readTy))))
                    result.insert_or_assign(
                        propName, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String, workspaceFolder->frontend.builtinTypes->stringType,
                                      false, false, Luau::TypeCorrectKind::Correct});
            }
            return result;
        }
    }
    else if (tag == "Enums")
    {
        auto it = workspaceFolder->frontend.globals.globalScope->importedTypeBindings.find("Enum");
        if (it == workspaceFolder->frontend.globals.globalScope->importedTypeBindings.end())
            return std::nullopt;

        Luau::AutocompleteEntryMap result;
        for (auto& [enumName, _] : it->second)
            result.insert_or_assign(enumName, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String,
                                                  workspaceFolder->frontend.builtinTypes->stringType, false, false, Luau::TypeCorrectKind::Correct});

        return result;
    }
    else if (tag == "CreatableInstances")
    {
        Luau::AutocompleteEntryMap result;
        if (metadata)
        {
            for (const auto& className : metadata->CREATABLE_INSTANCES)
                result.insert_or_assign(
                    className, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String, workspaceFolder->frontend.builtinTypes->stringType, false,
                                   false, Luau::TypeCorrectKind::Correct});
        }
        return result;
    }
    else if (tag == "Services")
    {
        Luau::AutocompleteEntryMap result;

        // We are autocompleting a `game:GetService("$1")` call, so we set a flag to
        // highlight this so that we can prioritise common services first in the list
        if (metadata)
        {
            for (const auto& className : metadata->SERVICES)
                result.insert_or_assign(
                    className, Luau::AutocompleteEntry{Luau::AutocompleteEntryKind::String, workspaceFolder->frontend.builtinTypes->stringType, false,
                                   false, Luau::TypeCorrectKind::Correct});
        }

        return result;
    }

    return std::nullopt;
}

const char* RobloxPlatform::handleSortText(
    const Luau::Frontend& frontend, const std::string& name, const Luau::AutocompleteEntry& entry, const std::unordered_set<std::string>& tags)
{
    // If it's a `game:GetSerivce("$1")` call, then prioritise common services
    if (tags.count("Services"))
        if (auto it = std::find(std::begin(COMMON_SERVICES), std::end(COMMON_SERVICES), name); it != std::end(COMMON_SERVICES))
            return SortText::PrioritisedSuggestion;

    // If calling a property on ServiceProvider, then prioritise these properties
    auto& completionGlobals = FFlag::LuauSolverV2 ? frontend.globals : frontend.globalsForAutocomplete;
    if (auto dataModelType = completionGlobals.globalScope->lookupType("ServiceProvider");
        dataModelType && Luau::get<Luau::ExternType>(dataModelType->type) && entry.containingExternType &&
        Luau::isSubclass(entry.containingExternType.value(), Luau::get<Luau::ExternType>(dataModelType->type)) && !entry.wrongIndexType)
    {
        if (auto it = std::find(std::begin(COMMON_SERVICE_PROVIDER_PROPERTIES), std::end(COMMON_SERVICE_PROVIDER_PROPERTIES), name);
            it != std::end(COMMON_SERVICE_PROVIDER_PROPERTIES))
            return SortText::PrioritisedSuggestion;
    }

    // If calling a property on an Instance, then prioritise these properties
    else if (auto instanceType = completionGlobals.globalScope->lookupType("Instance");
        instanceType && Luau::get<Luau::ExternType>(instanceType->type) && entry.containingExternType &&
        Luau::isSubclass(entry.containingExternType.value(), Luau::get<Luau::ExternType>(instanceType->type)) && !entry.wrongIndexType)
    {
        if (auto it = std::find(std::begin(COMMON_INSTANCE_PROPERTIES), std::end(COMMON_INSTANCE_PROPERTIES), name);
            it != std::end(COMMON_INSTANCE_PROPERTIES))
            return SortText::PrioritisedSuggestion;
    }

    return nullptr;
}

std::optional<lsp::CompletionItemKind> RobloxPlatform::handleEntryKind(const Luau::AutocompleteEntry& entry)
{
    if (entry.type.has_value())
    {
        auto id = Luau::follow(entry.type.value());

        if (auto ttv = Luau::get<Luau::TableType>(id))
        {
            // Special case the RBXScriptSignal type as a connection
            if (ttv->name && ttv->name.value() == "RBXScriptSignal")
                return lsp::CompletionItemKind::Event;
        }
    }

    return std::nullopt;
}

// Track declarations by identity so a write to a different local with the same name is harmless.
struct ServiceAliasVisitor : Luau::AstVisitor
{
    Luau::Position position;
    bool writingName = false;
    std::unordered_map<Luau::AstLocal*, std::string> services;

    explicit ServiceAliasVisitor(Luau::Position position)
        : position(position)
    {
    }

    bool visit(Luau::AstStatLocal* stat) override
    {
        if (stat->vars.size != 1 || stat->values.size != 1 || !isGetService(stat->values.data[0]))
            return true;

        auto call = stat->values.data[0]->as<Luau::AstExprCall>();
        if (call->self && call->args.size == 1)
        {
            if (auto literal = call->args.data[0]->as<Luau::AstExprConstantString>())
                services.emplace(stat->vars.data[0], std::string(literal->value.data, literal->value.size));
        }
        return true;
    }

    void invalidate(Luau::AstExpr* target)
    {
        // Completing an assignment target must not turn it into a write to an existing service.
        // An indexed target such as RS.Name still reads the service itself.
        if ((target->is<Luau::AstExprGlobal>() || target->is<Luau::AstExprLocal>()) && target->location.containsClosed(position))
            writingName = true;

        if (auto local = target->as<Luau::AstExprLocal>())
            services.erase(local->local);
    }

    bool visit(Luau::AstStatAssign* stat) override
    {
        for (auto target : stat->vars)
            invalidate(target);
        return true;
    }

    bool visit(Luau::AstStatCompoundAssign* stat) override
    {
        invalidate(stat->var);
        return true;
    }

    bool visit(Luau::AstStatFunction* stat) override
    {
        invalidate(stat->name);
        return true;
    }

    std::unordered_map<std::string, Luau::AstLocal*> visibleAliases(const Luau::Scope& scope) const
    {
        std::unordered_map<std::string, Luau::AstLocal*> aliases;
        if (services.empty())
            return aliases;

        // Nested scopes and repeated declarations can hide earlier imports.
        std::unordered_map<Luau::AstName, Luau::AstLocal*> visible;
        for (auto current = &scope; current; current = current->parent.get())
        {
            for (const auto& [symbol, binding] : current->bindings)
            {
                if (!symbol.local || binding.location.end >= position)
                    continue;

                auto& local = visible[symbol.local->name];
                if (!local || local->location.begin < symbol.local->location.begin)
                    local = symbol.local;
            }
        }

        // Prefer the most recent visible alias when several locals refer to one service.
        for (const auto& [name, local] : visible)
        {
            auto it = services.find(local);
            if (it == services.end())
                continue;

            auto& alias = aliases[it->second];
            if (!alias || alias->location.begin < local->location.begin)
                alias = local;
        }
        return aliases;
    }
};

void RobloxPlatform::handleSuggestImports(const TextDocument& textDocument, const Luau::SourceModule& module, const Luau::Scope& scope,
    Luau::Position position, const ClientConfiguration& config, size_t hotCommentsLineNumber, bool completingTypeReferencePrefix,
    std::vector<lsp::CompletionItem>& items)
{
    LUAU_TIMETRACE_SCOPE("RobloxPlatform::handleSuggestImports", "LSP");

    // Find all import calls
    Luau::LanguageServer::AutoImports::RobloxFindImportsVisitor importsVisitor;
    importsVisitor.visit(module.root);

    if (config.completion.imports.suggestServices && !completingTypeReferencePrefix && workspaceFolder->definitionsFileMetadata)
    {
        // The line map is for edit placement. It keeps only one declaration per name and skips function expressions.
        ServiceAliasVisitor visitor(position);
        module.root->visit(&visitor);
        auto aliases = visitor.visibleAliases(scope);

        const RobloxDefinitionsFileMetadata metadata = *workspaceFolder->definitionsFileMetadata;
        for (const auto& service : metadata.SERVICES)
        {
            if ((!config.completion.imports.includedServices.empty() && !contains(config.completion.imports.includedServices, service)) ||
                contains(config.completion.imports.excludedServices, service))
                continue;

            if (auto it = aliases.find(service); it != aliases.end())
            {
                // A declaration elsewhere in the file need not be visible at the cursor.
                if (visitor.writingName || it->second->name == service.c_str() ||
                    std::any_of(items.begin(), items.end(),
                        [&](const auto& item)
                        {
                            return item.label == service;
                        }))
                    continue;

                lsp::CompletionItem item;
                item.label = service;
                item.kind = lsp::CompletionItemKind::Variable;
                item.insertText = it->second->name.value;
                item.detail = "Use existing local " + std::string(it->second->name.value);
                item.sortText = SortText::AutoImports;
                items.emplace_back(std::move(item));
                continue;
            }

            if (contains(importsVisitor.serviceLineMap, service))
                continue;

            size_t lineNumber = importsVisitor.findBestLineForService(service, hotCommentsLineNumber);

            bool appendNewline = false;
            if (config.completion.imports.separateGroupsWithLine && importsVisitor.firstRequireLine &&
                importsVisitor.firstRequireLine.value() - lineNumber == 0)
                appendNewline = true;

            items.emplace_back(createSuggestService(service, lineNumber, appendNewline, config.completion.imports.useConst));
        }
    }

    if (config.completion.imports.suggestRequires)
    {
        if (config.completion.imports.stringRequires.enabled)
        {
            Luau::LanguageServer::AutoImports::StringRequireAutoImporterContext ctx{
                module.name,
                Luau::NotNull(&textDocument),
                getAutoImportsModuleVisitor(module.name),
                Luau::NotNull(workspaceFolder),
                Luau::NotNull(&config.completion.imports),
                hotCommentsLineNumber,
                Luau::NotNull(&importsVisitor),
                getAutoImportsRequirePathComputer(module.name, config.completion.imports.requireStyle),
            };

            return Luau::LanguageServer::AutoImports::suggestStringRequires(ctx, items);
        }
        else
        {
            Luau::LanguageServer::AutoImports::InstanceRequireAutoImporterContext ctx{
                module.name,
                Luau::NotNull(&textDocument),
                Luau::NotNull(&workspaceFolder->frontend),
                Luau::NotNull(workspaceFolder),
                Luau::NotNull(&config.completion.imports),
                hotCommentsLineNumber,
                Luau::NotNull(&importsVisitor),
                Luau::NotNull(this),
            };

            return Luau::LanguageServer::AutoImports::suggestInstanceRequires(ctx, items);
        }
    }
}
