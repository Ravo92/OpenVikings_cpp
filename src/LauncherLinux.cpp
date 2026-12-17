#include "GameApplication.h"
#include "X2DApplication.h"
#include "platform/PosixCommandLine.h"

#include <cstdio>

int main(int argc, char** argv)
{
	auto commandLine = NRemaster::Platform::GameCommandLine(argc, argv);

	NRemaster::InitializeGame(NRemaster::EGameVariant::Cultures2);
	NXSys2DApp::SApplicationControl control;
	control.commandLine = commandLine.data();

	if (NRemaster::RunGame(control))
		return 0;

	std::fprintf(stderr, "OpenVikings startup failed. Check the DataX directory and selected language.\n");

	return 1;
}