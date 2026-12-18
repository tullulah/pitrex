/* vmm_host.h — put in front of every source of the menu (the Makefile's -include).
 *
 * The menu uses the C library's file calls. On this board those are the baremetal tree's
 * wrapper over the card (osWrapper.h turns fopen into __fopen and so on; ../vi_on_sdk provides
 * them). That header renames the calls with macros, so the C library's own headers have to be
 * read BEFORE it — after it, their declarations of chdir and the rest would be renamed too,
 * and clash with the wrapper's.
 */
#ifndef VMM_HOST_H
#define VMM_HOST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <vectrex/osWrapper.h>

#endif
