// Convert a complete Morton tile at a time. The compiler resolves the
// pixel format and all eight horizontal sample offsets before execution.
template<unsigned Format>
static void to_rgb(const uint8_t *src, uint8_t *dst, unsigned w, unsigned h, bool flip) {
    const unsigned step = fb_bpp(Format);
    for (unsigned y=0;y<h;y+=8) {
        for (unsigned x=0;x<w;x+=8,src+=64*step) {
            for (unsigned j=0;j<8;++j) {
                unsigned oy=flip ? h-1-y-j : y+j;
                auto *row=dst+3*(oy*w+x);
                const auto *tile=src+morton8(0,j)*step;
                #pragma GCC unroll 8
                for (unsigned i=0;i<8;++i)
                    fb_encode(FB_RGB8,fb_decode(Format,tile+morton8(i,0)*step),row+i*3);
            }
        }
    }
}
