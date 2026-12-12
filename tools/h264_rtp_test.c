/* Host-side unit test: gcc -D_GNU_SOURCE -I package/bambu_panel/src package/bambu_panel/src/h264_rtp.c tools/h264_rtp_test.c -o /tmp/test_h264 */
#include "h264_rtp.h"
#include <stdio.h>
#include <string.h>
static int count; static unsigned char last[512]; static size_t lastlen;
static void cb(const uint8_t *n, size_t l, void *u){(void)u;count++;lastlen=l;memcpy(last,n,l<sizeof(last)?l:sizeof(last));}
static void rtp(uint8_t *b,uint8_t pt,const uint8_t*p,size_t n){memset(b,0,12);b[0]=0x80;b[1]=pt;memcpy(b+12,p,n);}
int main(void){
 h264_depacketizer_t d;h264_depacketizer_init(&d);uint8_t b[256];
 uint8_t s[]={0x65,0x88,0x84,0x00};rtp(b,96,s,sizeof(s));h264_depacketizer_push(&d,b,12+sizeof(s),cb,NULL);
 if(count!=1||lastlen!=4||last[0]!=0x65){printf("single FAIL\n");return 1;}
 uint8_t stap[]={24,0,2,0x67,0x42,0,2,0x68,0xce};rtp(b,96,stap,sizeof(stap));h264_depacketizer_push(&d,b,12+sizeof(stap),cb,NULL);
 if(count!=3||lastlen!=2||last[0]!=0x68){printf("stap FAIL count=%d len=%zu\n",count,lastlen);return 2;}
 uint8_t fu1[]={0x7c,0x85,0x88,0x84};uint8_t fu2[]={0x7c,0x05,0x00,0x11};uint8_t fu3[]={0x7c,0x45,0x22,0x33};
 rtp(b,96,fu1,sizeof(fu1));h264_depacketizer_push(&d,b,12+sizeof(fu1),cb,NULL);
 rtp(b,96,fu2,sizeof(fu2));h264_depacketizer_push(&d,b,12+sizeof(fu2),cb,NULL);
 rtp(b,96,fu3,sizeof(fu3));h264_depacketizer_push(&d,b,12+sizeof(fu3),cb,NULL);
 if(count!=4||lastlen!=7||last[0]!=0x65){printf("fu FAIL count=%d len=%zu\n",count,lastlen);return 3;}
 printf("h264 rtp OK count=%d fu_len=%zu\n",count,lastlen);h264_depacketizer_free(&d);return 0;
}
