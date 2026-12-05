#pragma once
namespace FatFS {
enum class Error {
	NONE,
	NO_FILESYSTEM,
	NO_FILE,
	NO_PATH,
	WRITE_PROTECTED,
	NOT_ENOUGH_CORE,
	EXIST,
};
class File {};
class Directory {};
class Filesystem {};
} // namespace FatFS
