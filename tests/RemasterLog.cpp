#include "RemasterLog.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using namespace NRemaster::Logging;

static std::string ReadLog(const fs::path& directory)
{
	const fs::directory_iterator entry(directory);

	if (entry == fs::directory_iterator{ })
		return { };

	std::ifstream stream(entry->path());

	return { std::istreambuf_iterator<char>(stream), { } };
}

int main()
{
	const auto previous = fs::current_path();
	const auto root = fs::temp_directory_path() / ("ov-log-test-" + std::to_string(ProcessId()));

	if (!fs::create_directory(root))
		return 1;

	fs::current_path(root);
	Initialize("game -other");
	const bool disabled = !Write(ECategory::Renderer, "disabled") && !fs::exists("logs");
	Initialize("game \"-LOG:renderer\" -log:ai");
	fs::current_path(previous);
	Event(ECategory::Renderer, "render", "width=%d", 640);
	const bool accepted = Write(ECategory::AI, "{\"tick\":45}\n");
	Shutdown();

	const auto renderer = ReadLog(root / "logs/Renderer");
	const auto ai = ReadLog(root / "logs/AI");
	const bool ok = disabled && accepted && !Enabled(ECategory::AI) && !fs::exists(root / "logs/Network") &&
	                renderer.find("[1] log_start: ") != std::string::npos && renderer.find("[2] render: width=640\n") != std::string::npos &&
	                ai == "{\"sequence\":3,\"tick\":45}\n" && renderer.find("[4] log_end: ") != std::string::npos;
	fs::remove_all(root);

	return ok ? 0 : 2;
}