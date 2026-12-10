/* The inline wrappers of the client header (64-bit and double calls, "..." calls), compiled as ordinary
** functions for the link library: a program can then take their address and link without the inlines. */
#define SQLITE3_BUILD_STUBS 1
#define SQLITE3_DEFINE_WRAPPERS 1
#include "sqlite3.h"
