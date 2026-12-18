/* feedcheck.c <feed.xml> <seed> — feed.c given a feed saved to a file in pieces of random
 * size (1 to 3000 bytes, from the seed: every place a piece can end is a place the reader
 * must pick up from), and what it found printed a field a line for compare_feed.py. */
#include <stdio.h>
#include <stdlib.h>
#include "feed.h"
static struct feed f;
int main(int argc, char **argv)
{
    FILE *in = fopen(argv[1], "rb");
    if (!in || argc < 3) return 2;
    srand((unsigned)atoi(argv[2]));
    static char buf[3000];
    feed_begin(&f);
    for (;;) {
        const int want = 1 + rand() % (int)sizeof buf;
        const int n = (int)fread(buf, 1, (size_t)want, in);
        if (n <= 0 || feed_full(&f)) break;
        feed_put(&f, buf, n);
    }
    printf("channel\t%s\n", f.title);
    for (int i = 0; i < f.items; i++)
        printf("item\t%s\t%s\t%u\t%u\t%s\n", f.item[i].title, f.item[i].url, (unsigned)f.item[i].seconds, (unsigned)f.item[i].bytes, f.item[i].date);
    return 0;
}
