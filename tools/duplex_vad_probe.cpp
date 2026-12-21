#include "vad_wrapper.h"
#include <cstdio>
#include <cstdlib>
int main(int argc,char **argv){
 for(int j=1;j<argc;j++){
 for(int n=512;n<=960;n+=448){
 auto e=vad_engine_create("/tmp/model",16000);
 FILE *f=fopen(argv[j],"rb"); if(!f||!e)return 2;
 short b[960]={};int hits=0;
 for(int i=0;i<12;i++)vad_process_audio(e,b,n);
 while(fread(b,2,n,f)==(size_t)n){
 vad_process_audio(e,b,n);
 hits+=vad_is_speech_detected(e);
 vad_pop(e);
 }
 printf("%s step=%d hits=%d\n",argv[j],n,hits);
 fclose(f);vad_engine_destroy(e);
 }
 }
}