#pragma once
#include <windows.h>

// {E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}  -- must match scripts/install.ps1 and scripts/emergency-disable.bat
static const GUID CLSID_HowdyProvider = {0xe9f4d31c, 0x5c94, 0x41bf, {0x8e, 0xdb, 0xf6, 0x4e, 0x8f, 0xc6, 0xee, 0x15}};
#define HOWDY_CLSID_STRING L"{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}"
#define HOWDY_PROVIDER_NAME L"Howdy for Windows"
