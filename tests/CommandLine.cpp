#include "MasterPropertyManager.h"
#include "platform/PosixCommandLine.h"

#include <iterator>
#include <string>

int main()
{
	NMasterPropertyManager::CPropertyManager properties;
	const char* arguments[] = {
		"openvikings", "intro_skip", "set_language:4", "offset:-3", "use_data_file_1:My Data/base.lib",
		"start_map:data\\maps\\campaign_01_01", "quoted:\"keep these quotes around the value\"", "-log:renderer"
	};
	const auto commandLine = NRemaster::Platform::GameCommandLine(std::size(arguments), arguments);
	properties.Property_WorkOnCommandLine(commandLine.c_str());
	const auto matches = [&](const char* name, const std::string& expected)
	{
		const auto* text = properties.Property_GetStringValuePtr(name);

		return text && text == expected;
	};

	if (!properties.Property_DoesExists("intro_skip") || properties.Property_GetIntegerValue("set_language") != 4 ||
	    properties.Property_GetIntegerValue("offset") != -3 || properties.Property_GetIntegerValue("absent", 42) != 42)
		return 1;

	if (!matches("use_data_file_1", "My Data/base.lib") || !matches("start_map", "data\\maps\\campaign_01_01") ||
	    !matches("quoted", "keep these quotes around the value"))
		return 2;

	const std::string limit(199, 'x');
	const auto oversized = limit + 'x';
	const auto raw = limit + ":4 " + oversized + ":5 ok:\"" + limit + "\" too_long:\"" + oversized + " ignored_flag\" final:7";
	properties.Property_WorkOnCommandLine(raw.c_str());

	if (properties.Property_GetIntegerValue(limit.c_str()) != 4 || properties.Property_DoesExists(oversized.c_str()) ||
	    !matches("ok", limit) || properties.Property_DoesExists("too_long") || properties.Property_DoesExists("ignored_flag") ||
	    properties.Property_GetIntegerValue("final") != 7)
		return 3;

	return 0;
}