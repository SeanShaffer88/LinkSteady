#pragma once
#include <windows.h>

// Opens a separate elevated editor for one confirmed physical adapter.
DWORD LaunchAdapterTuning(HWND window, const GUID& adapter, HANDLE& process);
