#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ikeda.h"
#include "fastmath.h"
float br_sintab[2049];
#define BLK 256
/* argv: kit secondi voci(quante insieme) */
int main(int c, char **v){ int kit=atoi(v[1]), sec=atoi(v[2]), nv=atoi(v[3]); unsigned n=sec*44100u,i; float l[BLK],r[BLK],sl[BLK],sr[BLK];
 static ikeda_engine_t ik; for (int i = 0; i <= 2048; i++) br_sintab[i] = fm_sinf(6.2831853f * (float)i / 2048.0f); ikeda_init(&ik); ik.on=1; ik.kit=kit; ik.level=0.8f; ik.rev_send=0.3f;
 for(i=0;i+BLK<=n;i+=BLK){ if((i/BLK)%22==0) for(int k=0;k<nv;k++) ikeda_trigger_voice(&ik,k,1,6000);
   memset(l,0,sizeof l);memset(r,0,sizeof r);memset(sl,0,sizeof sl);memset(sr,0,sizeof sr);
   ikeda_render(&ik,l,r,sl,sr,BLK);} printf("%g\n",l[0]); return 0;}
