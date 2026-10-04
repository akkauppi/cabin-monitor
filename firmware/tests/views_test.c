#include "views.h"
#include "cabin_board.h"
#include "cabin_text.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static unsigned char image[300][400];
static unsigned clipped;
static void pixel(int x,int y) {
    if(x<0 || x>=400 || y<0 || y>=300){clipped++;return;}
    image[y][x]=1;
}
void cabin_board_text(int x,int y,const char *text,int scale) {cabin_text_draw(x,y,text,scale,pixel);}
void cabin_board_rect(int x,int y,unsigned w,unsigned h) {for(unsigned a=0;a<w;a++)for(unsigned b=0;b<h;b++)pixel(x+(int)a,y+(int)b);}
static void save(const char *path) {
    FILE *f=fopen(path,"wb");assert(f);fprintf(f,"P5\n400 300\n255\n");
    for(unsigned y=0;y<300;y++)for(unsigned x=0;x<400;x++)fputc(image[y][x]?0:255,f);
    fclose(f);
}
int main(void) {
    assert(cabin_name_valid("Sisällä"));assert(cabin_name_valid("ÄäÖöÅå"));
    assert(cabin_text_length("LÄMPÖTILA") == 9);
    assert(!cabin_name_valid("Bad\nname"));assert(!cabin_name_valid("\xc3"));
    assert(!cabin_name_valid("\xc3\xff"));assert(!cabin_name_valid("🏡"));
    assert(cabin_name_valid("ääääääääääääääääääääääää"));
    assert(!cabin_name_valid("äääääääääääääääääääääääää"));
    cabin_text_draw(0,0,"ÄÖÅ",1,pixel);assert(image[0][1] && image[0][3] && image[0][7] && image[0][9] && image[0][14]);
    cabin_view_sensor_t tags[5]={
        {.name="Sisällä",.temperature=22.9,.humidity=42.5,.valid=true,.age_seconds=2},
        {.name="Ulkona",.temperature=-12.3,.humidity=81.4,.valid=true,.age_seconds=15},
        {.name="Sauna",.temperature=78.4,.humidity=35.0,.valid=true,.age_seconds=301},
        {.name="Aitta",.temperature=11.1,.humidity=62.3,.valid=true,.warning=true},
        {.name="Varasto",.temperature=NAN,.humidity=NAN,.valid=false},
    };
    for(unsigned count=0;count<=5;count++)for(unsigned page=0;page<count+2;page++) {
        memset(image,0,sizeof image);clipped=0;cabin_view_values(tags,count,page);
        cabin_board_text(8,283,"KEY: SEURAAVA 1/7   PIDÄ 5 S: ASETUKSET",1);
        assert(!clipped);
        if(count==4 && page==0)save("/tmp/cabin-host-tests/display-focus.pgm");
        if(count==4 && page==4)save("/tmp/cabin-host-tests/display-overview.pgm");
        if(count==4 && page==5)save("/tmp/cabin-host-tests/display-humidity.pgm");
        if(count==5 && page==5)save("/tmp/cabin-host-tests/display-five.pgm");
    }
    puts("PASS Finnish UTF-8 names/glyphs, missing/stale values and all 0–5 sensor layouts without clipping");
}
