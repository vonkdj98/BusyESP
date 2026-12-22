// The plain look, used when no personal version is chosen at build time.
// A personal version (personal/<name>.c, built with -D PERSON=<name>) supplies its own theme_get().
#include "light.h"

#ifndef LIGHT_PERSON
static const theme_t THEME = {.name = "plain"};

const theme_t *theme_get(void) { return &THEME; }
#endif
