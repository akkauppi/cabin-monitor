#include "views.h"
#include "cabin_board.h"
#include "cabin_text.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void number(char out[16], double value) {
    if(!isfinite(value)) {strcpy(out,"--");return;}
    snprintf(out,16,"%.1f",value);
    for(char *p=out;*p;p++)if(*p=='.')*p=',';
}
static const char *state(const cabin_view_sensor_t *s) {
    return !s->valid ? "EI TIETOA" : s->age_seconds>=300 ? "VANHENTUNUT" :
        s->warning ? "VAROITUS" : s->suspect ? "TARKISTA" : "";
}
static void label(int x,int y,const char *name,unsigned max,int scale) {
    char text[49];unsigned chars=0,bytes=0;
    for(const unsigned char *p=(const unsigned char *)name; *p && chars<max && bytes<sizeof(text)-3;chars++) {
        text[bytes++]=(char)*p++;
        if((unsigned char)text[bytes-1]==0xc3 && *p)text[bytes++]=(char)*p++;
    }
    text[bytes]=0;cabin_board_text(x,y,text,scale);
}
void cabin_view_values(const cabin_view_sensor_t *s,unsigned count,unsigned page) {
    if(count>5)count=5;
    if(!count) {
        cabin_board_text(10,25,"EI ANTUREITA",3);
        cabin_board_text(10,92,"LISÄÄ ANTURIT",2);
        cabin_board_text(10,120,"VERKKONÄKYMÄN ASETUKSISTA",2);
        return;
    }
    char value[16],text[64];
    if(page<count) {
        const cabin_view_sensor_t *focus=&s[page];
        int scale=cabin_text_length(focus->name)>20?2:3;
        label(10,6,focus->name,24,scale);
        number(value,focus->valid?focus->temperature:NAN);
        int large=cabin_text_length(value)>5?8:10;
        cabin_board_text(8,38,value,large);
        cabin_board_text(8+(int)cabin_text_length(value)*6*large,82,"°C",3);
        number(value,focus->valid?focus->humidity:NAN);
        snprintf(text,sizeof text,"KOSTEUS %s %%",value);
        cabin_board_text(10,136,text,2);
        cabin_board_text(10,158,state(focus),1);
        cabin_board_rect(8,173,384,1);
        unsigned cell=0;
        for(unsigned i=0;i<count;i++)if(i!=page) {
            int x=10+(int)(cell%2)*196,y=178+(int)(cell/2)*50;
            label(x,y,s[i].name,15,2);
            number(value,s[i].valid?s[i].temperature:NAN);
            snprintf(text,sizeof text,"%s °C%s",value,s[i].age_seconds>=300 || s[i].warning?" !":"");
            cabin_board_text(x,y+18,text,3);cell++;
        }
        if(count==1) {
            snprintf(text,sizeof text,focus->valid?"MITTAUS %u S SITTEN":"ODOTETAAN MITTAUSTA",(unsigned)focus->age_seconds);
            cabin_board_text(10,197,text,2);
        }
    } else {
        bool humidity=page==count+1;
        cabin_board_text(10,4,humidity?"KOSTEUS":"LÄMPÖTILAT",2);
        if(count<=4) {
            for(unsigned i=0;i<count;i++) {
                int x=10+(int)(i%2)*196,y=38+(int)(i/2)*113;
                label(x,y,s[i].name,15,2);
                number(value,s[i].valid?(humidity?s[i].humidity:s[i].temperature):NAN);
                cabin_board_text(x,y+23,value,cabin_text_length(value)>5?4:5);
                cabin_board_text(x+155,y+45,humidity?"%":"°C",2);
                cabin_board_text(x,y+77,state(&s[i]),1);
            }
            cabin_board_rect(199,38,1,220);
            if(count>2)cabin_board_rect(8,145,384,1);
        } else for(unsigned i=0;i<count;i++) {
            int y=35+(int)i*45;
            label(10,y+7,s[i].name,14,2);
            number(value,s[i].valid?(humidity?s[i].humidity:s[i].temperature):NAN);
            snprintf(text,sizeof text,"%s %s",value,humidity?"%":"°C");
            cabin_board_text(190,y,text,3);
            cabin_board_text(10,y+26,state(&s[i]),1);
            cabin_board_rect(8,y+42,384,1);
        }
    }
}
