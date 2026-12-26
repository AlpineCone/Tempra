#pragma once

#include "server/Workspace.h"

#include <llvm/Support/JSON.h>

#include <deque>
#include <string>

namespace tempra
{

/// Answers what an editor asks about a file, in the form of the Language Server
/// Protocol. Every function may give null, which means that there is nothing to say.
class Answers
{
public:
    explicit Answers(Workspace& workspace) : workspace(workspace) {}

    llvm::json::Value hover(const std::string& path, EditorPosition position);
    /// The same as `hover` for one of the links in the last answers.
    llvm::json::Value explain(int64_t link);
    llvm::json::Value definition(const std::string& path, EditorPosition position);
    llvm::json::Value typeDefinition(const std::string& path, EditorPosition position);
    llvm::json::Value implementations(const std::string& path, EditorPosition position);
    llvm::json::Value references(const std::string& path, EditorPosition position, bool withDeclaration);
    /// The functions with something at a place: that one itself, those that use it, and those
    /// that it uses. The last two get an item of the first one.
    llvm::json::Value callItems(const std::string& path, EditorPosition position);
    llvm::json::Value callsTo(const llvm::json::Object& item);
    llvm::json::Value callsFrom(const llvm::json::Object& item);
    llvm::json::Value highlights(const std::string& path, EditorPosition position);
    llvm::json::Value prepareRename(const std::string& path, EditorPosition position);
    /// Sets `problem` if the name cannot be changed.
    llvm::json::Value rename(const std::string& path, EditorPosition position, const std::string& name, std::string& problem);
    llvm::json::Value symbols(const std::string& path);
    llvm::json::Value symbolsOfAll(const std::string& query);
    llvm::json::Value foldings(const std::string& path);
    llvm::json::Value selections(const std::string& path, const std::vector<EditorPosition>& positions);
    llvm::json::Value colors(const std::string& path);
    llvm::json::Value typeHints(const std::string& path, EditorPosition from, EditorPosition to);
    llvm::json::Value formatting(const std::string& path);
    llvm::json::Value signature(const std::string& path, EditorPosition position);
    llvm::json::Value fixes(const std::string& path, EditorPosition from, EditorPosition to);

    /// What may be written at a place. Keeps the answer for `details`. Most spaces that somebody
    /// types are no question, so nothing is there after them, except for the methods to override.
    llvm::json::Value suggestions(const std::string& path, EditorPosition position, bool isAfterSpace = false);
    /// Adds the documentation to one of the last suggestions.
    llvm::json::Value details(llvm::json::Object item);

    /// The problems in everything that is open, by the path of each file.
    /// Those without any are there as well.
    std::map<std::string, llvm::json::Array> problems();

    /// The kinds of words that `colors` tells apart, in the order of their numbers.
    static llvm::json::Array colorNames();

private:
    llvm::json::Array symbolsOfAll(const std::string& query, bool hasMistake);

    /// A name in a file, and what it means.
    struct Place
    {
        std::shared_ptr<const View> view;
        const Module* module = nullptr;
        const NameUse* use = nullptr;
        const Definition* definition = nullptr;
    };

    struct SuggestedView
    {
        std::shared_ptr<const View> view;
        std::vector<Definition> items;
    };

    /// What people can go on to from one explanation. Links count from `first`.
    struct Explained
    {
        std::shared_ptr<const View> view;
        std::vector<Definition> links;
        int64_t first = 0;
    };

    /// Text in Markdown about something, and the names in it that lead further.
    struct Explanation
    {
        std::string text;
        std::map<std::string, Definition> links;
    };

    Workspace& workspace;
    SuggestedView suggested;
    SuggestedView suggestedMethods; ///< To override. Counted down from -1.
    /// The last ones, because an editor can still show them after a question about something else.
    std::deque<Explained> explained;
    int64_t nextLink = 1;

    Place find(const std::string& path, EditorPosition position);
    llvm::json::Value rangeOf(const Module& module, SourceRange range) const;
    llvm::json::Value locationOf(const Module& module, SourceRange range);
    /// Where something is declared, or null.
    llvm::json::Value locationOf(const View& view, const Definition& definition);
    /// The same name in an interface and in what implements it.
    static std::vector<const Definition*> family(const View& view, const Definition* definition);
    std::vector<std::pair<const Module*, SourceRange>> usesOf(const View& view, const std::vector<const Definition*>& definitions) const;

    /// A place where a name is used, in one of the open projects.
    struct Use
    {
        std::shared_ptr<const View> view;
        const Module* module = nullptr;
        SourceRange range;
        bool isDeclaration = false;
    };

    /// The function, type or test around a place in a file, for a list of calls.
    llvm::json::Value callItem(const Module& module, uint32_t offset);
    /// What an item of a list of calls is about.
    Place placeOf(const llvm::json::Object& item);

    /// All uses of what is at a place, each of them once.
    std::vector<Use> usesEverywhere(const Place& place);
    void addProblems(const View& view, bool ofOwn, std::map<std::string, llvm::json::Array>& result);

    /// The methods that the class around a place can override there, whole and ready to fill in.
    /// `begin` and `end` are around the letters that are there of a name.
    llvm::json::Array methodsToOverride(const std::string& path, const SourceFile& file, const TokenList& tokens, uint32_t begin, uint32_t end);

    /// `cast` and the like for the value next to what somebody writes from `begin` to `end`, which
    /// goes between the parentheses.
    /// Empty if there is none.
    llvm::json::Array castsOf(const std::string& path, uint32_t begin, uint32_t end);

    static std::string codeOf(const View& view, const Definition& definition, Explanation& explanation);
    static std::string documentationOf(const View& view, const Definition& definition, Explanation& explanation);
    static Explanation describe(const View& view, const Definition& definition);
    llvm::json::Value explainAll(const std::shared_ptr<const View>& view, const Definition& definition);
    /// Puts the names of an explanation that lead further into an answer.
    llvm::json::Object rememberLinks(const std::shared_ptr<const View>& view, const Explanation& made);
    /// What a name in a comment means, such as a type in the documentation of a function.
    std::optional<std::pair<Definition, SourceRange>> findInComment(const Place& place, uint32_t offset) const;
    llvm::json::Value aboutKeyword(const Module& module, uint32_t offset) const;
    static std::optional<Headers::Description> describeInC(const View& view, const Definition& definition);
};

/// The address of a file for the editor, and back.
std::string addressOf(const std::string& path);
std::string pathOfAddress(const std::string& address);
/// Reads a position out of a message. What is missing in it is 0.
EditorPosition positionIn(const llvm::json::Object* object);

/// Whether this type stands for a function that can be called.
inline bool isCallable(const Type* type)
{
    return type->is(TypeKind::Function);
}

/// Where another import goes, and what to write there.
uint32_t placeForImport(const Module& module);
std::string textForImport(const Module& module, const std::string& name);
/// The same for any number of them, in one text. Empty without any.
std::string textForImports(const Module& module, const std::vector<std::string>& names);

llvm::json::Object positionToJson(EditorPosition position);

/// What a value can be asked for: the struct behind a pointer, an optional or a list.
const TypeInfo* infoOf(const Type* type);

/// The name in the declaration of a type. Null if it has none; `storage` keeps it.
const Name* nameOfOrigin(const TypeInfo& info, Name& storage);

llvm::json::Object markdown(const std::string& text);

} // namespace tempra
