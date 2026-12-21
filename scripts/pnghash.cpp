// pnghash IN.png OUT.raw : decode a PNG to a canonical form ("RGBA <w> <h>\n" + 8-bit RGBA pixels).
// The golden scripts hash this instead of the PNG file, because the compressed bytes depend on the
// encoder (ImageIO on macOS, stb_image_write elsewhere) while the pixels must be identical.
#include <cstdio>
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: pnghash in.png out.raw\n"); return 2; }
    int w, h, n;
    FILE *f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    unsigned char *px = stbi_load_from_file(f, &w, &h, &n, 4);
    fclose(f);
    if (!px) { fprintf(stderr, "cannot decode %s: %s\n", argv[1], stbi_failure_reason()); return 1; }
    FILE *o = fopen(argv[2], "wb");
    if (!o) return 1;
    fprintf(o, "RGBA %d %d\n", w, h);
    fwrite(px, 4, (size_t)w * h, o);
    fclose(o);
    stbi_image_free(px);
    return 0;
}
