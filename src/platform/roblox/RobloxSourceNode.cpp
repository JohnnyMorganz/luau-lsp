#include "LSP/JsonRpc.hpp"
#include "Platform/RobloxPlatform.hpp"
#include <queue>

SourceNode::SourceNode(
    std::string name, std::string className, std::vector<std::string> filePaths, std::vector<SourceNode*> children, bool pluginManaged)
    : name(std::move(name))
    , className(std::move(className))
    , filePaths(std::move(filePaths))
    , children(std::move(children))
    , pluginManaged(pluginManaged)
{
}

bool SourceNode::isScript() const
{
    return className == "ModuleScript" || className == "Script" || className == "LocalScript";
}

/// NOTE: Use `WorkspaceFileResolver::getRealPathFromSourceNode()` instead of this function where
/// possible, as that will ensure it is relative to the correct workspace root.
std::optional<std::string> SourceNode::getScriptFilePath() const
{
    for (const auto& path : filePaths)
    {
        const auto uri = Uri::file(path);
        if (uri.extension() == ".lua" || uri.extension() == ".luau")
        {
            return path;
        }
        else if ((uri.extension() == ".json" || uri.extension() == ".jsonc") && isScript() && !endsWith(uri.filename(), ".meta.json") &&
                 !endsWith(uri.filename(), ".meta.jsonc"))
        {
            return path;
        }
        else if (uri.extension() == ".toml" && isScript())
        {
            return path;
        }
        else if ((uri.extension() == ".yaml" || uri.extension() == ".yml") && isScript())
        {
            return path;
        }
    }
    return std::nullopt;
}

Luau::SourceCode::Type SourceNode::sourceCodeType() const
{
    if (className == "ServerScript" || className == "LocalScript")
    {
        return Luau::SourceCode::Type::Script;
    }
    else if (className == "ModuleScript")
    {
        return Luau::SourceCode::Type::Module;
    }
    else
    {
        return Luau::SourceCode::Type::None;
    }
}

std::optional<SourceNode*> SourceNode::findChild(const std::string& childName) const
{
    for (const auto& child : children)
        if (child->name == childName)
            return child;
    return std::nullopt;
}

std::optional<const SourceNode*> SourceNode::findDescendant(const std::string& childName) const
{
    // Peforms a BFS search
    std::queue<const SourceNode*> queue{};

    // TODO: this isn't so great, we shouldn't really be making a new shared ptr here
    // but since we know this will never get returned, we'll leave it alone for now
    queue.push(this);

    while (!queue.empty())
    {
        auto next = queue.front();
        queue.pop();

        for (const auto& child : next->children)
        {
            if (child->name == childName)
                return child;
            queue.push(child);
        }
    }
    return std::nullopt;
}

bool SourceNode::containsFilePaths(bool includeNonScripts) const
{
    // When includeNonScripts is true: plugin-managed nodes need to persist even when they don't map
    // to a script file. Otherwise, non-script Studio instances disappear after sourcemap reloads.
    // When includeNonScripts is false: only nodes with file paths (scripts) are retained.
    return (includeNonScripts && pluginManaged) || !filePaths.empty() || std::any_of(children.begin(), children.end(),
                                     [includeNonScripts](const auto* child)
                                     {
                                         return child->containsFilePaths(includeNonScripts);
                                     });
}

std::optional<const SourceNode*> SourceNode::findAncestor(const std::string& ancestorName) const
{
    auto current = parent;
    while (current)
    {
        if (current->name == ancestorName)
            return current;
        current = current->parent;
    }
    return std::nullopt;
}

bool SourceNode::isAncestorOf(const SourceNode* other) const
{
    for (auto n = other->parent; n; n = n->parent)
        if (n == this)
            return true;
    return false;
}

const SourceNode* SourceNode::walkPath(const std::string& path) const
{
    const SourceNode* base = this;
    size_t start = 0;
    while (start < path.size())
    {
        if (path.compare(start, 2, "./") == 0)
        {
            start += 2;
            continue;
        }

        size_t end = path.find('/', start);
        std::string segment = (end == std::string::npos) ? path.substr(start) : path.substr(start, end - start);
        start = (end == std::string::npos) ? path.size() : end + 1;

        if (segment.empty() || segment == ".")
            continue;

        if (segment == "..")
        {
            base = base->parent;
            if (!base)
                return nullptr;
        }
        else
        {
            auto child = base->findChild(segment);
            if (!child)
                return nullptr;
            base = *child;
        }
    }

    return base;
}

void SourceNode::clearCachedTypes() const
{
    tys.clear();
    for (const auto& child : children)
        child->clearCachedTypes();
}

SourceNode* SourceNode::fromJson(const json& j, Luau::TypedAllocator<SourceNode>& allocator)
{
    auto name = j.at("name").get<std::string>();
    auto className = j.at("className").get<std::string>();

    std::vector<std::string> filePaths;
    if (j.contains("filePaths"))
        j.at("filePaths").get_to(filePaths);

    std::vector<SourceNode*> children;
    if (j.contains("children"))
    {
        for (auto& child : j.at("children"))
            children.emplace_back(SourceNode::fromJson(child, allocator));
    }

    bool pluginManaged = j.contains("pluginManaged") && j.at("pluginManaged").get<bool>();

    return allocator.allocate(SourceNode(std::move(name), std::move(className), std::move(filePaths), std::move(children), pluginManaged));
}

// Only includes nodes with filepaths to avoid writing every Instance in the DataModel to `sourcemap.json`
// except plugin-managed nodes (when includeNonScripts), which are persisted to retain Studio-only
// non-script DataModel structure across sourcemap reloads.
ordered_json SourceNode::toJson(bool includeNonScripts) const
{
    ordered_json node;
    node["name"] = name;
    node["className"] = className;
    if (pluginManaged)
    {
        // When a plugin-managed node is no longer in the plugin info, it must be pruned.
        // However, when the sourcemap is re-read (ex: file change, reopened editor, LSP restart)
        // that would make all nodes NOT plugin-managed, so nothing could ever be removed after that.
        // Therefore, we need to persist pluginManaged in the json.
        node["pluginManaged"] = pluginManaged;
    }

    if (!filePaths.empty())
    {
        node["filePaths"] = filePaths;
    }

    if (!children.empty())
    {
        ordered_json children_array = ordered_json::array();
        for (const auto* child : children)
        {
            if (!child->containsFilePaths(includeNonScripts))
            {
                continue;
            }
            children_array.emplace_back(child->toJson(includeNonScripts));
        }
        if (!children_array.empty())
        {
            node["children"] = children_array;
        }
    }

    return node;
}
