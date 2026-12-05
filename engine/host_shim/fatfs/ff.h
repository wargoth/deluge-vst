#pragma once
#include <cstdint>
enum FRESULT { FR_OK = 0, FR_INT_ERR = 1, FR_NO_FILE = 4, FR_NO_PATH = 5, FR_WRITE_PROTECTED = 10, FR_EXIST = 8, FR_NOT_ENOUGH_CORE = 17, FR_NO_FILESYSTEM = 13 };
struct FIL {};
struct FILINFO {};
struct FilePointer {};
using UINT = unsigned int;
