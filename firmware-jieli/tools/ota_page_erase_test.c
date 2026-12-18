/* Host check for the sector-RMW erase plan.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -I../src ota_page_erase_test.c -o t && ./t
 */
#define OIPC_OTA_ERASE_TEST
#include "../src/ota_page_erase.c"
