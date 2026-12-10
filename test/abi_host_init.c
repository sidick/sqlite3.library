/* Host only: the library initialises its own OS layer at start-up, so a client
** program does not. On the host the same client is linked straight to the OS
** layer, which needs this call first. */
#include "osif.h"
__attribute__((constructor)) static void abi_host_init(void){ os_config(); }
