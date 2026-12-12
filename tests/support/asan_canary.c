/* Built only with UI_ENABLE_ASAN. Writes one byte past a heap block; CTest
 * expects this process to fail, which proves the sanitizer is really active. */
#include <stdlib.h>

int main(void) {
  volatile char *p = malloc(4);
  if (p == NULL)
    return 0;
  p[4] = 1;
  free((void *)p);
  return 0;
}
