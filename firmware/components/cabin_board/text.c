/* SPDX-License-Identifier: Apache-2.0 */
#include "cabin_text.h"
#include <string.h>
#include <ctype.h>
#include <stdint.h>
static const uint8_t glyphs[][5] = {
    {62, 81, 73, 69, 62},  {0, 66, 127, 64, 0},   {98, 81, 73, 73, 70},   {34, 65, 73, 73, 54},
    {24, 20, 18, 127, 16}, {39, 69, 69, 69, 57},  {60, 74, 73, 73, 48},   {1, 113, 9, 5, 3},
    {54, 73, 73, 73, 54},  {6, 73, 73, 41, 30},   {126, 17, 17, 17, 126}, {127, 73, 73, 73, 54},
    {62, 65, 65, 65, 34},  {127, 65, 65, 34, 28}, {127, 73, 73, 73, 65},  {127, 9, 9, 9, 1},
    {62, 65, 73, 73, 122}, {127, 8, 8, 8, 127},   {0, 65, 127, 65, 0},    {32, 64, 65, 63, 1},
    {127, 8, 20, 34, 65},  {127, 64, 64, 64, 64}, {127, 2, 12, 2, 127},   {127, 4, 8, 16, 127},
    {62, 65, 65, 65, 62},  {127, 9, 9, 9, 6},     {62, 65, 81, 33, 94},   {127, 9, 25, 41, 70},
    {38, 73, 73, 73, 50},  {1, 1, 127, 1, 1},     {63, 64, 64, 64, 63},   {31, 32, 64, 32, 31},
    {63, 64, 56, 64, 63},  {99, 20, 8, 20, 99},   {3, 4, 120, 4, 3},      {97, 81, 73, 69, 67}};

static unsigned next(const unsigned char **text) {
    unsigned c=*(*text)++;
    if(c==0xc3 && **text) {unsigned low=*(*text)++; return 0xc0u+(low&63u);}
    if(c==0xc2 && **text==0xb0) {++*text;return 0xb0;}
    return c;
}
bool cabin_name_valid(const char *text) {
    if(!text || !*text)return false;
    unsigned count=0;
    for(const unsigned char *p=(const unsigned char *)text; *p;) {
        if(++count>24)return false;
        if(*p>=32 && *p<=126) {p++;continue;}
        if(*p++!=0xc3)return false;
        unsigned c=*p;
        if(c!=0x84 && c!=0x85 && c!=0x96 && c!=0xa4 && c!=0xa5 && c!=0xb6)return false;
        p++;
    }
    return true;
}
unsigned cabin_text_length(const char *text) {
    unsigned length=0;
    for(const unsigned char *p=(const unsigned char *)text; *p && length<512;length++)next(&p);
    return length;
}
void cabin_text_draw(int x,int y,const char *text,int scale,cabin_pixel_fn pixel) {
    if(!text || !pixel || scale<1 || scale>12)return;
    for(const unsigned char *p=(const unsigned char *)text;*p && x<400;x+=6*scale) {
        unsigned c=next(&p);bool umlaut=false,ring=false;
        if(c==0xe4 || c==0xc4) {c='A';umlaut=true;}
        if(c==0xf6 || c==0xd6) {c='O';umlaut=true;}
        if(c==0xe5 || c==0xc5) {c='A';ring=true;}
        if(c<128)c=(unsigned)toupper((unsigned char)c);
        uint8_t special[5]={0};const uint8_t *g=special;
        if(c>='0' && c<='9')g=glyphs[c-'0'];
        else if(c>='A' && c<='Z')g=glyphs[10+c-'A'];
        else switch(c) {
        case ' ':break;
        case '-':memset(special,8,5);break;
        case '.':special[2]=64;break;
        case ',':special[1]=64;special[2]=32;break;
        case ':':special[2]=36;break;
        case '/':special[0]=64;special[1]=32;special[2]=8;special[3]=4;special[4]=1;break;
        case '%':special[0]=99;special[1]=19;special[2]=8;special[3]=100;special[4]=99;break;
        case 0xb0:special[1]=7;special[2]=5;special[3]=7;break;
        case '+':special[0]=8;special[1]=8;special[2]=62;special[3]=8;special[4]=8;break;
        case '!':special[2]=95;break;
        case '(':special[2]=62;special[3]=65;break;
        case ')':special[1]=65;special[2]=62;break;
        default:special[0]=2;special[1]=1;special[2]=81;special[3]=9;special[4]=6;break;
        }
        for(int col=0;col<5;col++)for(int row=0;row<9;row++) {
            bool dot = row>=2 ? (g[col] & (1u<<(row-2)))!=0 :
                umlaut ? row==0 && (col==1 || col==3) : ring && ((row==0 && col==2)||(row==1 &&(col==1 || col==3)));
            if(dot)for(int dx=0;dx<scale;dx++)for(int dy=0;dy<scale;dy++)pixel(x+col*scale+dx,y+row*scale+dy);
        }
    }
}
