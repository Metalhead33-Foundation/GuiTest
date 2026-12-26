/**
 * @file DocumentationTests.cpp
 * @brief Checks that the Markdown note tree is complete, linked and stable.
 *
 * Every page of the generated reference is a file in this repository: the notes under
 * `docs/` and the module `README.md` files, which carry a `\page` line because Doxygen
 * renders a subdirectory README as directory documentation otherwise
 * (`docs/DOCUMENTATION.md` §11). These checks are the executable form of that document:
 * they read the files, so a page that has no id, is missing from its folder index, or is
 * named by a typo fails here instead of silently dropping out of the site. The same reader
 * validates every table, because a malformed table renders as slightly wrong prose rather
 * than as an error.
 *
 * The checks are structural on purpose. They cannot tell whether a sentence is true or
 * useful; that remains a review question.
 */
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief Repository root, injected by `UnitTests.pro` so the checks never depend on the working directory.
const fs::path& sourceRoot()
{
	static const fs::path root{UNITTESTS_SOURCE_ROOT};
	return root;
}

/// @brief Reads a text file whole.
/// @param path File to read.
/// @return The file's contents, or an empty string when it cannot be opened.
std::string readFile(const fs::path& path)
{
	std::ifstream stream(path, std::ios::binary);
	if (!stream)
		return {};
	return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

/// @brief Every Markdown file directly inside a folder, sorted by name.
/// @param folder Folder to enumerate.
/// @return The `.md` files in @p folder, `index.md` included.
std::vector<fs::path> markdownFiles(const fs::path& folder)
{
	std::vector<fs::path> files;
	if (!fs::is_directory(folder))
		return files;
	for (const fs::directory_entry& entry : fs::directory_iterator(folder)) {
		if (entry.is_regular_file() && entry.path().extension() == ".md")
			files.push_back(entry.path());
	}
	std::sort(files.begin(), files.end());
	return files;
}

/// @brief Extracts the explicit `{#id}` from a note's `# Title` line.
/// @param note Markdown file to inspect.
/// @return The id without braces, or an empty string when the title line has none.
std::string titleId(const fs::path& note)
{
	std::ifstream stream(note);
	std::string line;
	while (std::getline(stream, line)) {
		if (line.rfind("# ", 0) != 0)
			continue;
		const std::size_t open = line.rfind("{#");
		if (open == std::string::npos)
			return {};
		const std::size_t close = line.find('}', open);
		if (close == std::string::npos)
			return {};
		return line.substr(open + 2, close - open - 2);
	}
	return {};
}

/// @brief Extracts the visible title text from a note's `# Title` line.
/// @param note Markdown file to inspect.
/// @return The title without its `{#id}`, or an empty string when there is no title line.
std::string titleText(const fs::path& note)
{
	std::ifstream stream(note);
	std::string line;
	while (std::getline(stream, line)) {
		if (line.rfind("# ", 0) != 0)
			continue;
		const std::size_t open = line.rfind("{#");
		std::string text = open == std::string::npos ? line.substr(2) : line.substr(2, open - 2);
		while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
			text.pop_back();
		return text;
	}
	return {};
}

/// @brief Reads the id from a module README's `\page <id> <Title>` line.
/// @param readme Module README to inspect.
/// @return The page id, or an empty string when the line is absent.
std::string modulePageId(const fs::path& readme)
{
	std::ifstream stream(readme);
	std::string line;
	while (std::getline(stream, line)) {
		if (line.rfind("\\page ", 0) != 0)
			continue;
		const std::size_t begin = 6;
		const std::size_t end = line.find(' ', begin);
		return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
	}
	return {};
}

/// @brief Collects every `\subpage <id>` target in an index page.
/// @param index Index page to scan.
/// @return The ids the page claims as children.
std::set<std::string> subpageRows(const fs::path& index)
{
	static const std::string command = "\\subpage ";
	const std::string text = readFile(index);
	std::set<std::string> rows;
	for (std::size_t at = text.find(command); at != std::string::npos;
	     at = text.find(command, at + command.size())) {
		const std::size_t begin = at + command.size();
		std::size_t end = begin;
		while (end < text.size()
		       && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_'))
			++end;
		if (end > begin)
			rows.insert(text.substr(begin, end - begin));
	}
	return rows;
}

/// @brief The page id a module folder must declare: `mod_` plus its lower-case name.
/// @param folder Module folder name, for example `KaldiVK`.
/// @return The expected id, for example `mod_kaldivk`.
std::string expectedModuleId(const std::string& folder)
{
	std::string id = "mod_";
	for (const char character : folder)
		id += static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
	return id;
}

/// @brief Every folder that holds notes, relative to `docs/`; the empty string is `docs/` itself.
const std::vector<std::string> kNoteFolders{"", "tutorials", "graphics", "gui", "text", "networking"};

/// @brief Pages that live next to the code they document instead of under `docs/`.
///
/// They are listed by a `docs/` index (the MML specification is listed by the text node,
/// and the imported WasmJIT note tree by the root node), so their ids have to be visible
/// to the index-row check even though they are outside the folders that hold notes.
const std::vector<std::string> kExternalPages{"Lib/Lotte/Text/MML.md", "WasmJIT/docs/index.md"};

/// @brief `docs/index.md`, the five note-folder indexes, and the index-only `modules/` page.
/// @return The index pages, in tree order.
std::vector<fs::path> indexPages()
{
	std::vector<fs::path> pages{sourceRoot() / "docs" / "index.md"};
	for (const std::string& folder : kNoteFolders) {
		if (!folder.empty())
			pages.push_back(sourceRoot() / "docs" / folder / "index.md");
	}
	pages.push_back(sourceRoot() / "docs" / "modules" / "index.md");
	return pages;
}

/// @brief Folders whose immediate children can be modules: the root, `Lib/`, `Tools/` and `Plugins/`.
///
/// The engine libraries live under `Lib/`, the plugins under `Plugins/`, the offline tools
/// under `Tools/`, and the harnesses (`Sandbox`, `UnitTests`) plus the nested `WasmJIT`
/// project stay at the root
/// (`README.md`, "Repository layout"). A module is an immediate subdirectory of one of those
/// that carries a `README.md`; its page id is `mod_` plus the folder's lower-case name, so
/// the parent does not appear in the id.
const std::vector<std::string> kModuleParents{"", "Lib", "Tools", "Plugins"};

/// @brief Every module folder: an immediate subdirectory that has a README and is not tooling.
/// @return The module folders, sorted by path.
std::vector<fs::path> moduleFolders()
{
	std::vector<fs::path> folders;
	for (const std::string& parent : kModuleParents) {
		const fs::path base = parent.empty() ? sourceRoot() : sourceRoot() / parent;
		if (!fs::is_directory(base))
			continue;
		for (const fs::directory_entry& entry : fs::directory_iterator(base)) {
			const std::string name = entry.path().filename().string();
			if (!entry.is_directory() || name.empty() || name.front() == '.')
				continue;
			if (name == "extern" || name == "build" || name == "docs")
				continue;
			if (fs::is_regular_file(entry.path() / "README.md"))
				folders.push_back(entry.path());
		}
	}
	std::sort(folders.begin(), folders.end());
	return folders;
}


/// @brief Collects every declared page id: note titles, index titles and module `\page` lines.
/// @return The declared ids.
std::set<std::string> declaredPageIds()
{
	std::set<std::string> ids;
	for (const fs::path& index : indexPages()) {
		const std::string id = titleId(index);
		if (!id.empty())
			ids.insert(id);
	}
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder)) {
			if (note.filename() == "index.md")
				continue;
			const std::string id = titleId(note);
			if (!id.empty())
				ids.insert(id);
		}
	}
	for (const fs::path& module : moduleFolders()) {
		const std::string id = modulePageId(module / "README.md");
		if (!id.empty())
			ids.insert(id);
	}
	for (const std::string& page : kExternalPages) {
		const std::string id = titleId(sourceRoot() / page);
		if (!id.empty())
			ids.insert(id);
	}
	return ids;
}

/// @brief Checks whether a `##` heading names the References section, ignoring a numeric prefix.
/// @param heading Heading text after the `##` marker.
/// @return `true` when the heading is `References` or `<number>. References`.
bool isReferencesHeading(const std::string& heading)
{
	std::string text = heading;
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
		text.erase(text.begin());
	std::size_t digits = 0;
	while (digits < text.size() && std::isdigit(static_cast<unsigned char>(text[digits])))
		++digits;
	if (digits > 0 && digits + 1 < text.size() && text[digits] == '.')
		text = text.substr(digits + 1);
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
		text.erase(text.begin());
	while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
		text.pop_back();
	return text == "References";
}

/// @brief One malformed table, as the check reports it.
struct TableProblem {
	/// @brief One-based line number in the document.
	std::size_t line = 0;
	/// @brief What is wrong with it.
	std::string message;
};

/// @brief The result of walking one document: how many tables were seen, and what is wrong.
struct TableReport {
	std::size_t tables = 0;
	std::vector<TableProblem> problems;
};

/// @brief True when a line's first non-space character is a table pipe.
bool isTableRow(const std::string& line)
{
	const std::size_t first = line.find_first_not_of(" \t");
	return first != std::string::npos && line[first] == '|';
}

/// @brief True when a trimmed line is an ATX heading (`#`, `##`, ... followed by a space).
bool isHeading(const std::string& line)
{
	const std::size_t first = line.find_first_not_of(" \t");
	if (first == std::string::npos || line[first] != '#')
		return false;
	std::size_t hashes = 0;
	while (first + hashes < line.size() && line[first + hashes] == '#')
		++hashes;
	return hashes <= 6 && first + hashes < line.size() && line[first + hashes] == ' ';
}

/// @brief Splits a table row into cells.
/// @param line The row.
/// @param pipeInCode Set when an unescaped `|` sits inside an inline code span.
/// @return The trimmed cells, in order.
///
/// `\|` is an escape (which is how a cell spells a literal pipe) and a `|` inside a `` `code span` ``
/// is *not* one - it splits the cell, which is the defect this splitter's second output exists to
/// report.
std::vector<std::string> tableCells(const std::string& line, bool& pipeInCode)
{
	pipeInCode = false;
	std::string body = line;
	const std::size_t first = body.find_first_not_of(" \t");
	if (first != std::string::npos)
		body.erase(0, first);
	const std::size_t last = body.find_last_not_of(" \t");
	if (last != std::string::npos)
		body.erase(last + 1);
	if (!body.empty() && body.front() == '|')
		body.erase(body.begin());
	if (body.size() >= 1 && body.back() == '|' &&
		(body.size() < 2 || body[body.size() - 2] != '\\'))
		body.pop_back();

	std::vector<std::string> cells;
	std::string current;
	bool inCode = false;
	for (std::size_t at = 0; at < body.size(); ++at) {
		const char character = body[at];
		if (character == '\\' && at + 1 < body.size()) {
			current += character;
			current += body[++at];
			continue;
		}
		if (character == '`')
			inCode = !inCode;
		if (character == '|' && !inCode) {
			cells.push_back(current);
			current.clear();
			continue;
		}
		if (character == '|' && inCode)
			pipeInCode = true;
		current += character;
	}
	cells.push_back(current);
	for (std::string& cell : cells) {
		const std::size_t begin = cell.find_first_not_of(" \t");
		const std::size_t end = cell.find_last_not_of(" \t");
		cell = begin == std::string::npos ? std::string() : cell.substr(begin, end - begin + 1);
	}
	return cells;
}

/// @brief True when a cell is a `---` / `:--:` delimiter cell.
bool isDelimiterCell(const std::string& cell)
{
	if (cell.empty())
		return false;
	std::size_t at = 0;
	if (cell[at] == ':')
		++at;
	std::size_t dashes = 0;
	while (at < cell.size() && cell[at] == '-') {
		++dashes;
		++at;
	}
	if (dashes == 0)
		return false;
	if (at < cell.size() && cell[at] == ':')
		++at;
	return at == cell.size();
}

/// @brief Validates every table in one Markdown document.
/// @param text The document.
/// @return How many tables were checked, and what is malformed.
///
/// A table is a run of lines that start with `|`. The second line of the run must be a `---`
/// delimiter row, every later row must have the header's cell count, the run must be preceded by a
/// blank line (or a heading), and a cell must not hide a `|` inside an inline code span. A blank
/// line *inside* what was meant to be one table therefore fails on the fragment after it - a run
/// with no delimiter row - which is exactly the failure a two-chunk edit produces.
TableReport checkTables(const std::string& text)
{
	TableReport report;
	std::vector<std::string> lines;
	for (std::size_t at = 0; at < text.size();) {
		const std::size_t end = text.find('\n', at);
		lines.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
		if (end == std::string::npos)
			break;
		at = end + 1;
	}

	const auto trimmed = [&lines](std::size_t index) {
		const std::string& line = lines[index];
		const std::size_t first = line.find_first_not_of(" \t");
		const std::size_t last = line.find_last_not_of(" \t");
		return first == std::string::npos ? std::string() : line.substr(first, last - first + 1);
	};

	std::vector<std::size_t> block; // zero-based indices into `lines`
	bool inFence = false;
	const auto flush = [&]() {
		if (block.empty())
			return;
		++report.tables;
		const std::size_t headerLine = block[0] + 1;
		bool hidden = false;
		const std::vector<std::string> header = tableCells(lines[block[0]], hidden);
		if (hidden)
			report.problems.push_back({ headerLine, "header has a | inside an inline code span" });
		if (block.size() < 2) {
			report.problems.push_back({ headerLine, "table has a header but no delimiter row" });
			block.clear();
			return;
		}
		const std::size_t delimiterLine = block[1] + 1;
		bool delimiterHidden = false;
		const std::vector<std::string> delimiter = tableCells(lines[block[1]], delimiterHidden);
		for (const std::string& cell : delimiter) {
			if (isDelimiterCell(cell))
				continue;
			report.problems.push_back(
				{ delimiterLine,
				  "the second row of this block is not a --- delimiter row, so a blank line split "
				  "the table" });
			block.clear();
			return;
		}
		if (delimiter.size() != header.size())
			report.problems.push_back(
				{ delimiterLine, "delimiter and header have different cell counts" });
		for (std::size_t index = 2; index < block.size(); ++index) {
			bool rowHidden = false;
			const std::vector<std::string> row = tableCells(lines[block[index]], rowHidden);
			if (rowHidden)
				report.problems.push_back(
					{ block[index] + 1,
					  "a | inside an inline code span splits the cell - write the cell without it "
					  "(a code span cannot spell a literal pipe in a table)" });
			if (row.size() != header.size())
				report.problems.push_back(
					{ block[index] + 1, "row has " + std::to_string(row.size()) +
											" cells, the header has " +
											std::to_string(header.size()) });
		}
		block.clear();
	};

	for (std::size_t index = 0; index < lines.size(); ++index) {
		const std::string line = trimmed(index);
		if (line.rfind("```", 0) == 0) {
			flush();
			inFence = !inFence;
			continue;
		}
		if (inFence)
			continue;
		if (isTableRow(line)) {
			if (block.empty() && index > 0) {
				// A table needs a blank line (or a heading) above it, or a parser keeps reading the
				// paragraph and renders the whole table as text.
				const std::string previous = trimmed(index - 1);
				if (!previous.empty() && !isHeading(previous))
					report.problems.push_back({ index + 1, "table is not preceded by a blank line" });
			}
			block.push_back(index);
			continue;
		}
		flush();
	}
	flush();
	return report;
}

/// @brief Every Markdown file the note-tree checks read.
/// @return The files, sorted by path; `build/`, `extern/` and dot folders are skipped.
std::vector<fs::path> allMarkdownFiles()
{
	std::vector<fs::path> files;
	const fs::recursive_directory_iterator end;
	for (fs::recursive_directory_iterator entry(sourceRoot()); entry != end; ++entry) {
		const std::string name = entry->path().filename().string();
		if (entry->is_directory()) {
			if (name == "build" || name == "extern" || (!name.empty() && name.front() == '.'))
				entry.disable_recursion_pending();
			continue;
		}
		if (entry->path().extension() == ".md")
			files.push_back(entry->path());
	}
	std::sort(files.begin(), files.end());
	return files;
}

}

TEST_CASE("The source root is where the checks expect it", "[docs]")
{
	REQUIRE(fs::is_directory(sourceRoot() / "docs"));
	REQUIRE(fs::is_regular_file(sourceRoot() / "README.md"));
	REQUIRE(fs::is_regular_file(sourceRoot() / "Doxyfile"));
}

TEST_CASE("Every documentation note declares a page id", "[docs]")
{
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder)) {
			const std::string id = titleId(note);
			INFO("note: " << fs::relative(note, sourceRoot()).string());
			REQUIRE_FALSE(id.empty());
			if (note.filename() == "index.md") {
				REQUIRE(id.rfind("docs_", 0) == 0);
				REQUIRE(id.size() > std::string("docs_").size());
			} else {
				REQUIRE(id.rfind("doc_", 0) == 0);
			}
		}
	}
	for (const fs::path& index : indexPages()) {
		INFO("index: " << fs::relative(index, sourceRoot()).string());
		REQUIRE_FALSE(titleId(index).empty());
	}
}

TEST_CASE("Every documentation note is listed in its folder index", "[docs]")
{
	for (const std::string& folder : kNoteFolders) {
		const fs::path index = sourceRoot() / "docs" / folder / "index.md";
		const std::set<std::string> rows = subpageRows(index);
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder)) {
			if (note.filename() == "index.md")
				continue;
			INFO("note: " << fs::relative(note, sourceRoot()).string());
			INFO("index: " << fs::relative(index, sourceRoot()).string());
			REQUIRE(rows.count(titleId(note)) == 1);
		}
	}
}


TEST_CASE("Every index row resolves to a declared page", "[docs]")
{
	const std::set<std::string> declared = declaredPageIds();
	for (const fs::path& index : indexPages()) {
		for (const std::string& row : subpageRows(index)) {
			INFO("index: " << fs::relative(index, sourceRoot()).string());
			INFO("row: " << row);
			REQUIRE(declared.count(row) == 1);
		}
	}
}

TEST_CASE("Every module README is a page listed in the modules index", "[docs]")
{
	const fs::path index = sourceRoot() / "docs" / "modules" / "index.md";
	const std::set<std::string> rows = subpageRows(index);
	const std::vector<fs::path> modules = moduleFolders();
	REQUIRE_FALSE(modules.empty());
	for (const fs::path& module : modules) {
		const std::string expected = expectedModuleId(module.filename().string());
		const std::string declared = modulePageId(module / "README.md");
		INFO("module: " << module.filename().string());
		REQUIRE(declared == expected);
		REQUIRE(rows.count(declared) == 1);
	}
}

TEST_CASE("Page ids are unique", "[docs]")
{
	std::map<std::string, std::vector<std::string>> seen;
	for (const fs::path& index : indexPages()) {
		const std::string id = titleId(index);
		if (!id.empty())
			seen[id].push_back(fs::relative(index, sourceRoot()).string());
	}
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder)) {
			if (note.filename() == "index.md")
				continue;
			const std::string id = titleId(note);
			if (!id.empty())
				seen[id].push_back(fs::relative(note, sourceRoot()).string());
		}
	}
	for (const fs::path& module : moduleFolders()) {
		const std::string id = modulePageId(module / "README.md");
		if (!id.empty())
			seen[id].push_back(fs::relative(module / "README.md", sourceRoot()).string());
	}
	for (const std::string& page : kExternalPages) {
		const std::string id = titleId(sourceRoot() / page);
		if (!id.empty())
			seen[id].push_back(page);
	}
	for (const auto& entry : seen) {
		INFO("id: " << entry.first);
		REQUIRE(entry.second.size() == 1);
	}
}

TEST_CASE("References is the last section of every note", "[docs][references]")
{
	std::vector<fs::path> notes;
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder))
			notes.push_back(note);
	}
	REQUIRE_FALSE(notes.empty());
	for (const fs::path& note : notes) {
		// A folder index is a list of its children, not a note: it has no sections at all
		// (the next test case checks that), so it has no reference list to place. Every note
		// has one, and it is the last section (`docs/DOCUMENTATION.md` §11.2).
		if (note.filename() == "index.md")
			continue;
		std::ifstream stream(note);
		std::string line;
		std::string lastHeading;
		while (std::getline(stream, line)) {
			if (line.rfind("## ", 0) == 0)
				lastHeading = line.substr(3);
		}
		INFO("note: " << fs::relative(note, sourceRoot()).string());
		REQUIRE(isReferencesHeading(lastHeading));
	}
}


TEST_CASE("An index page has no sections of its own", "[docs]")
{
	// Doxygen puts a page's `##` headings into the navigation tree as children of that page:
	// an index page that grows sections shows `1. …`, `2. …` and `References` between itself
	// and its notes, which is what the tree is written to avoid (docs/DOCUMENTATION.md §11).
	for (const fs::path& index : indexPages()) {
		std::ifstream stream(index);
		std::string line;
		std::size_t lineNumber = 0;
		while (std::getline(stream, line)) {
			++lineNumber;
			const std::size_t first = line.find_first_not_of(" \t");
			if (first == std::string::npos || line.compare(first, 3, "## ") != 0)
				continue;
			INFO("index: " << fs::relative(index, sourceRoot()).string());
			INFO("line: " << lineNumber);
			FAIL_CHECK("an index page has no sections: it lists its children in \\subpage rows");
		}
	}
}

TEST_CASE("Every index page is listed in the docs index", "[docs]")
{
	// A folder node that no index names becomes a child of the main page instead of a child
	// of `Documentation` - the `gui` node sat beside `docs` for exactly this reason.
	const std::set<std::string> rows = subpageRows(sourceRoot() / "docs" / "index.md");
	for (const std::string& folder : kNoteFolders) {
		if (folder.empty())
			continue;
		const std::string id = "docs_" + folder + "_index";
		INFO("folder: " << folder);
		REQUIRE(rows.count(id) == 1);
	}
	REQUIRE(rows.count("docs_modules_index") == 1);
	const std::string readme = readFile(sourceRoot() / "README.md");
	REQUIRE(readme.find("\\subpage docs_index") != std::string::npos);
}

TEST_CASE("Every note title is short and unadorned", "[docs][titles]")
{
	// The `# Title` line is what the generated sidebar shows, so it stays a name: at most 40
	// characters, and no Markdown emphasis - Doxygen renders the title verbatim, so a bold
	// title shows its asterisks in the tree (docs/DOCUMENTATION.md §11.2).
	constexpr std::size_t kMaxTitleLength = 40;
	std::vector<fs::path> documents{ sourceRoot() / "README.md" };
	for (const fs::path& index : indexPages())
		documents.push_back(index);
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder))
			documents.push_back(note);
	}
	for (const std::string& page : kExternalPages)
		documents.push_back(sourceRoot() / page);
	for (const fs::path& module : moduleFolders())
		documents.push_back(module / "README.md");

	for (const fs::path& document : documents) {
		const std::string title = titleText(document);
		INFO("document: " << fs::relative(document, sourceRoot()).string());
		REQUIRE_FALSE(title.empty());
		REQUIRE(title.size() <= kMaxTitleLength);
		REQUIRE(title.find('*') == std::string::npos);
		REQUIRE(title.find('`') == std::string::npos);
	}
}


TEST_CASE("Every image referenced from Markdown exists and has a unique name", "[docs]")
{
	std::vector<fs::path> documents{sourceRoot() / "README.md"};
	for (const std::string& page : kExternalPages)
		documents.push_back(sourceRoot() / page);
	for (const std::string& folder : kNoteFolders) {
		for (const fs::path& note : markdownFiles(sourceRoot() / "docs" / folder))
			documents.push_back(note);
	}
	for (const fs::path& module : moduleFolders())
		documents.push_back(module / "README.md");

	// Doxygen copies a Markdown image into the output directory by its base name, so two
	// different files with the same name collide ("image file name ... is ambiguous") and
	// one of them silently wins. Map the base name to the file it actually resolves to.
	std::map<std::string, fs::path> images;
	std::size_t references = 0;
	for (const fs::path& document : documents) {
		const std::string text = readFile(document);
		for (std::size_t at = text.find("!["); at != std::string::npos; at = text.find("![", at + 2)) {
			const std::size_t altEnd = text.find(']', at);
			const std::size_t open = text.find("](", at);
			if (altEnd == std::string::npos || open != altEnd)
				continue;
			const std::size_t end = text.find(')', open + 2);
			if (end == std::string::npos)
				continue;
			std::string target = text.substr(open + 2, end - open - 2);
			const std::size_t space = target.find_first_of(" \t");
			if (space != std::string::npos)
				target.erase(space);
			if (target.rfind("http://", 0) == 0 || target.rfind("https://", 0) == 0)
				continue;

			const fs::path resolved = document.parent_path() / target;
			INFO("document: " << fs::relative(document, sourceRoot()).string());
			INFO("image: " << target);
			REQUIRE(fs::is_regular_file(resolved));
			++references;
			const std::string base = resolved.filename().string();
			const auto seen = images.find(base);
			if (seen == images.end()) {
				images.emplace(base, resolved.lexically_normal());
			} else {
				INFO("base name: " << base);
				REQUIRE(seen->second == resolved.lexically_normal());
			}
		}
	}
	REQUIRE(references > 0);
}


TEST_CASE("Every Elvavena and Euphemy header is listed in the reuse inventory", "[docs][reuse]")
{
	const std::string text = readFile(sourceRoot() / "docs" / "REUSE.md");
	std::set<std::string> listed;
	for (std::size_t at = text.find("](../"); at != std::string::npos;
	     at = text.find("](../", at + 1)) {
		const std::size_t begin = at + 5;
		const std::size_t end = text.find(')', begin);
		if (end == std::string::npos)
			continue;
		const std::string target = text.substr(begin, end - begin);
		if ((target.rfind("Lib/Elvavena/", 0) == 0 || target.rfind("Lib/Euphemy/", 0) == 0)
				&& target.size() >= 4 && target.compare(target.size() - 4, 4, ".hpp") == 0)
			listed.insert(target);
	}
	std::vector<std::string> missing;
	for (const std::string& module : { "Elvavena", "Euphemy" }) {
		for (const fs::directory_entry& entry :
				fs::recursive_directory_iterator(sourceRoot() / "Lib" / module)) {
			if (!entry.is_regular_file() || entry.path().extension() != ".hpp")
				continue;
			const std::string relative = fs::relative(entry.path(), sourceRoot()).generic_string();
			if (!listed.count(relative))
				missing.push_back(relative);
		}
	}
	std::sort(missing.begin(), missing.end());
	for (const std::string& header : missing)
		INFO("missing from docs/REUSE.md: " << header);
	REQUIRE(missing.empty());
}

TEST_CASE("Every Markdown table is well formed", "[docs][tables]")
{
	// A table is the one Markdown construct that fails *silently*: a blank line inside it, a row
	// with one cell too few, or a `|` hidden in a code span turns the table into a paragraph or
	// drops a column, and the rendered site just looks slightly wrong. The note tree is generated
	// by hand from several edits, so it is checked here rather than remembered.
	const std::vector<fs::path> documents = allMarkdownFiles();
	REQUIRE(documents.size() > 10);

	std::size_t tables = 0;
	for (const fs::path& document : documents) {
		const TableReport report = checkTables(readFile(document));
		tables += report.tables;
		for (const TableProblem& problem : report.problems) {
			INFO("document: " << fs::relative(document, sourceRoot()).string());
			INFO("line: " << problem.line);
			FAIL_CHECK(problem.message);
		}
	}
	// The tree really does contain tables; a reader that stopped finding them would pass vacuously.
	REQUIRE(tables > 20);
}

TEST_CASE("No hand-rolled binary endian helpers duplicate Elv::Io::DataStream", "[docs][reuse]")
{
	// Low-level foundation files that legitimately implement endian/varint/bit-packing primitives.
	const std::set<std::string> kExempt = {
		"Lib/Elvavena/Io/ElvDataStream.hpp",
		"Lib/Elvavena/Util/Serialization/ElvEndianness.hpp",
		"Lib/Elvavena/Io/ElvBitStream.hpp",
		"Lib/Elvavena/Util/Serialization/ElvChecksum.hpp",
		"UnitTests/tests/meta/DocumentationTests.cpp",
	};

	const std::regex kFuncDef(
		R"(^\s*(?:static\s+|inline\s+|constexpr\s+)*(?:void|bool|(?:std::)?u?int(?:16|32|64)_t|float|double)\s+(?:read|write|put|get|append|encode|decode)(?:Le|Be|LE|BE|Little|Big|U|I|S|F)?(?:16|32|64|Word)\s*\()");
	const std::regex kLambdaDef(
		R"(\b(?:const\s+)?auto\s+(?:read|write|put|get|append|encode|decode)(?:Le|Be|LE|BE|Little|Big|U|I|S|F)?(?:16|32|64|Word)\s*=)");

	auto stripComments = [](const std::string& source) {
		std::string out;
		out.reserve(source.size());
		bool inBlock = false;
		bool inLine = false;
		for (std::size_t i = 0; i < source.size(); ++i) {
			const char c = source[i];
			const char next = (i + 1 < source.size()) ? source[i + 1] : '\0';
			if (inBlock) {
				if (c == '*' && next == '/') {
					inBlock = false;
					++i;
				} else if (c == '\n') {
					out.push_back('\n');
				}
				continue;
			}
			if (inLine) {
				if (c == '\n') {
					inLine = false;
					out.push_back('\n');
				}
				continue;
			}
			if (c == '/' && next == '*') {
				inBlock = true;
				++i;
				continue;
			}
			if (c == '/' && next == '/') {
				inLine = true;
				++i;
				continue;
			}
			out.push_back(c);
		}
		return out;
	};

	std::vector<std::string> violations;
	std::size_t scannedFiles = 0;
	for (const std::string& root : { "Lib", "Plugins", "Sandbox", "UnitTests" }) {
		const fs::path dir = sourceRoot() / root;
		if (!fs::is_directory(dir))
			continue;
		for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir)) {
			if (!entry.is_regular_file())
				continue;
			const fs::path ext = entry.path().extension();
			if (ext != ".hpp" && ext != ".cpp" && ext != ".h")
				continue;
			const std::string relative = fs::relative(entry.path(), sourceRoot()).generic_string();
			if (kExempt.count(relative))
				continue;
			++scannedFiles;

			const std::string stripped = stripComments(readFile(entry.path()));
			std::size_t lineNo = 1;
			std::size_t lineStart = 0;
			while (lineStart <= stripped.size()) {
				const std::size_t lineEnd = stripped.find('\n', lineStart);
				const std::string line = (lineEnd == std::string::npos)
					? stripped.substr(lineStart)
					: stripped.substr(lineStart, lineEnd - lineStart);
				if (std::regex_search(line, kFuncDef) || std::regex_search(line, kLambdaDef)) {
					violations.push_back(relative + ":" + std::to_string(lineNo) + ": " + line);
				}
				if (lineEnd == std::string::npos)
					break;
				lineStart = lineEnd + 1;
				++lineNo;
			}
		}
	}

	REQUIRE(scannedFiles > 100);
	INFO("Use Elv::Io::DataStream<Elv::Util::Endian::Little|Big> over Elv::Io::Device, "
		 "Euph::Io::MemoryDevice, Euph::Io::StaticBufferWrapper, or Euph::Io::ConstBufferDevice "
		 "(see docs/REUSE.md §5.5).");
	for (const std::string& hit : violations) {
		INFO("hand-rolled endian helper: " << hit);
	}
	REQUIRE(violations.empty());
}

