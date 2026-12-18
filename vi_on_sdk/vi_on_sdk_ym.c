/* vi_on_sdk_ym.c — v_loadYM: a YM tune off the card, unpacked into frames of chip registers.
 *
 * His library's own (pitrex/vectrex/ymStuff.i: the file reader and the YM2..YM6 unpackers), as
 * it is: it only reads a file and fills a buffer, and the playing of what it unpacks is this
 * layer's (vi_on_sdk.c, v_initYM / v_playYM). A program that carries its own copy of that
 * file (the menu, zBlast) does not use this one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vectrex/vectrexInterface.h>
#include <vectrex/osWrapper.h>

#include <vectrex/ymStuff.i>
