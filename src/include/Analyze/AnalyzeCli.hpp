#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "argparse/argparse.hpp"

#include "Analyze/CliClient.hpp"

struct WorkspaceFileResolver;
class WorkspaceFolder;

std::unordered_map<std::string, std::string> processDefinitionsFilePaths(const argparse::ArgumentParser& program);

enum class ReportFormat
{
    Default,
    Luacheck,
    Gnu,
};

struct FilePathInformation
{
    Uri uri;
    std::string relativePath;
};

FilePathInformation getFilePath(const WorkspaceFileResolver* fileResolver, const std::string& moduleName);

bool analyzeFile(WorkspaceFolder& workspace, const std::string& path, ReportFormat format, bool annotate,
    std::unordered_set<std::string>& reportedModules, bool failOnWarnings);
std::vector<std::string> getFilesToAnalyze(const std::vector<std::string>& paths, WorkspaceFolder* workspace = nullptr);
void applySettings(const std::string& settingsContents, CliClient& client);
int startAnalyze(const argparse::ArgumentParser& program);
