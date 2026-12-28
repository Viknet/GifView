// Libraries loaded after launch, to not delay the first frame. Declare each
// function with LOAD_POINTER, then call LOAD for it.
#pragma once
#include <dlfcn.h>

#define LOAD_POINTER(name) static __typeof__(&name) p_##name;
// Clears `ok` if the function is missing.
#define LOAD(name) ok &= (p_##name = (__typeof__(p_##name))dlsym(library, #name)) != NULL;
