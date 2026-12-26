/* Writes a JPG in memory with mozjpeg's smallest-file settings. */
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include "jpeglib.h"
struct err{ struct jpeg_error_mgr m; jmp_buf j; };
static void fail(j_common_ptr c){ longjmp(((struct err*)c->err)->j,1); }
static void quiet(j_common_ptr c){ (void)c; }
int jpg_encode(const unsigned char*rgb,int w,int h,int q,unsigned char**out,unsigned long*n){
    struct jpeg_compress_struct c; struct err e; int y; *out=NULL; *n=0;
    c.err=jpeg_std_error(&e.m); e.m.error_exit=fail; e.m.output_message=quiet;
    if(setjmp(e.j)){ jpeg_destroy_compress(&c); return 0; }
    jpeg_create_compress(&c); jpeg_mem_dest(&c,out,n);
    c.image_width=w; c.image_height=h; c.input_components=3; c.in_color_space=JCS_RGB;
    jpeg_set_defaults(&c); jpeg_set_quality(&c,q,TRUE);
    if(q>=90){ c.comp_info[0].h_samp_factor=1; c.comp_info[0].v_samp_factor=1; }
    jpeg_start_compress(&c,TRUE);
    for(y=0;y<h;y++){ JSAMPROW r=(JSAMPROW)(rgb+(size_t)3*y*w); jpeg_write_scanlines(&c,&r,1); }
    jpeg_finish_compress(&c); jpeg_destroy_compress(&c); return 1;
}
void jpg_release(unsigned char*p){ free(p); }
