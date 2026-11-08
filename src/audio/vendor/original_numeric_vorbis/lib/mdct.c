/********************************************************************
 *                                                                  *
 * THIS FILE IS PART OF THE OggVorbis SOFTWARE CODEC SOURCE CODE.   *
 * USE, DISTRIBUTION AND REPRODUCTION OF THIS LIBRARY SOURCE IS     *
 * GOVERNED BY A BSD-STYLE SOURCE LICENSE INCLUDED WITH THIS SOURCE *
 * IN 'COPYING'. PLEASE READ THESE TERMS BEFORE DISTRIBUTING.       *
 *                                                                  *
 * THE OggVorbis SOURCE CODE IS (C) COPYRIGHT 1994-2009             *
 * by the Xiph.Org Foundation https://xiph.org/                     *
 *                                                                  *
 ********************************************************************

 function: normalized modified discrete cosine transform
           power of two length transform only [64 <= n ]

 Original algorithm adapted long ago from _The use of multirate filter
 banks for coding of high quality digital audio_, by T. Sporer,
 K. Brandenburg and B. Edler, collection of the European Signal
 Processing Conference (EUSIPCO), Amsterdam, June 1992, Vol.1, pp
 211-214

 The below code implements an algorithm that no longer looks much like
 that presented in the paper, but the basic structure remains if you
 dig deep enough to see it.

 This module DOES NOT INCLUDE code to generate/apply the window
 function.  Everybody has their own weird favorite including me... I
 happen to like the properties of y=sin(.5PI*sin^2(x)), but others may
 vehemently disagree.

 ********************************************************************/


#include <string.h>
#include <math.h>
#include "vorbis/codec.h"
#include "mdct.h"
#include "os.h"

/* build lookups for trig functions; also pre-figure scaling and
   some window function algebra. */

void mdct_init(mdct_lookup *lookup,int n){
  int   *bitrev=_ogg_malloc(sizeof(*bitrev)*(n/4));
  DATA_TYPE *T=_ogg_malloc(sizeof(*T)*(n+n/4));

  int i;
  int n2=n>>1;
  int log2n=0, bits=n;
  const float pi=0x1.921fb6p+1f; /* original 0x40490fdb */
  const float delta0=(float)((double)pi/(float)n);
  const float delta1=(float)((double)pi/(2*n));
  while(bits>1){log2n++;bits>>=1;}
  lookup->log2n=log2n;
  lookup->n=n;
  lookup->trig=T;
  lookup->bitrev=bitrev;

/* trig lookups... */

  for(i=0;i<n/4;i++){
    float a=(float)((4*i)*(double)delta0);
    double b=(2*i+1)*(double)delta1;
    float b_slot=(float)b; /* FST32 does not round the live cosine argument. */
    T[i*2]=(float)cos((double)a);
    T[i*2+1]=(float)-sin((double)a);
    T[n2+i*2]=(float)cos(b);
    T[n2+i*2+1]=(float)sin((double)b_slot);
  }
  for(i=0;i<n/8;i++){
    double c=(4*i+2)*(double)delta0;
    float c_slot=(float)c;
    T[n+i*2]=(float)(cos(c)*.5);
    T[n+i*2+1]=(float)(-sin((double)c_slot)*.5);
  }

  /* bitreverse lookup... */

  {
    int mask=(1<<(log2n-1))-1,i,j;
    int msb=1<<(log2n-2);
    for(i=0;i<n/8;i++){
      int acc=0;
      for(j=0;msb>>j;j++)
        if((msb>>j)&i)acc|=1<<j;
      bitrev[i*2]=((~acc)&mask)-1;
      bitrev[i*2+1]=acc;

    }
  }
  lookup->scale=(float)(4.0/(float)n);
}

/* 1003a98d: five scratch stores are real R32 barriers; r2/r3 stay live. */
STIN void mdct_butterfly_8(DATA_TYPE *x){
  float sum62=(float)((double)x[2]+x[6]); /* 1003a99b */
  float difference62=(float)((double)x[6]-x[2]); /* 1003a9a4 */
  double sum40=(double)x[0]+x[4];
  double difference40=(double)x[4]-x[0];
  double difference51;
  float difference73,sum51,sum73;
  x[6]=(float)(sum40+sum62);
  x[4]=(float)((double)sum62-sum40);
  difference51=(double)x[5]-x[1];
  difference73=(float)((double)x[7]-x[3]); /* 1003a9cd */
  x[0]=(float)((double)difference62+difference51);
  x[2]=(float)((double)difference62-difference51);
  sum51=(float)((double)x[1]+x[5]); /* 1003a9e7 */
  sum73=(float)((double)x[3]+x[7]); /* 1003a9f0 */
  x[3]=(float)((double)difference73+difference40);
  x[1]=(float)((double)difference73-difference40);
  x[7]=(float)((double)sum73+sum51);
  x[5]=(float)((double)sum73-sum51);
}

/* 1003a8b5: the first pair spills, later pairs retain x87 differences. */
STIN void mdct_butterfly_16(DATA_TYPE *x){
  double r0=(float)((double)x[1]-x[9]); /* 1003a8c7 */
  double r1=(float)((double)x[0]-x[8]); /* 1003a8ce */
  x[8]=(float)((double)x[8]+x[0]);
  x[9]=(float)((double)x[9]+x[1]);
  x[0]=(float)((r1+r0)*cPI2_8);
  x[1]=(float)((r0-r1)*cPI2_8);
  r0=(double)x[3]-x[11];
  r1=(double)x[10]-x[2];
  x[10]=(float)((double)x[2]+x[10]);
  x[11]=(float)((double)x[3]+x[11]);
  x[2]=(float)r0;
  x[3]=(float)r1;
  r0=(double)x[12]-x[4];
  r1=(double)x[13]-x[5];
  x[12]=(float)((double)x[12]+x[4]);
  x[13]=(float)((double)x[5]+x[13]);
  x[4]=(float)((r0-r1)*cPI2_8);
  x[5]=(float)((r1+r0)*cPI2_8);
  r0=(double)x[14]-x[6];
  r1=(double)x[15]-x[7];
  x[14]=(float)((double)x[14]+x[6]);
  x[15]=(float)((double)x[7]+x[15]);
  x[6]=(float)r0;
  x[7]=(float)r1;
  mdct_butterfly_8(x);
  mdct_butterfly_8(x+8);
}

/* 32 point butterfly. Only the 28/12 and 26/10 pairs spill to binary32. */
STIN void mdct_butterfly_32(DATA_TYPE *x){
  double r0=(double)x[30]-x[14], r1=(double)x[31]-x[15];
  x[30]=(float)((double)x[14]+x[30]);
  x[31]=(float)((double)x[31]+x[15]);
  x[14]=(float)r0;
  x[15]=(float)r1;

  r0=(float)((double)x[28]-x[12]); /* 1003a71d */
  r1=(float)((double)x[29]-x[13]); /* 1003a726 */
  x[28]=(float)((double)x[12]+x[28]);
  x[29]=(float)((double)x[29]+x[13]);
  x[12]=(float)(r0*cPI1_8-r1*cPI3_8);
  x[13]=(float)(r1*cPI1_8+r0*cPI3_8);

  r0=(float)((double)x[26]-x[10]); /* 1003a76b */
  r1=(float)((double)x[27]-x[11]); /* 1003a774 */
  x[26]=(float)((double)x[10]+x[26]);
  x[27]=(float)((double)x[27]+x[11]);
  x[10]=(float)((r0-r1)*cPI2_8);
  x[11]=(float)((r1+r0)*cPI2_8);

  r0=(double)x[24]-x[8];
  r1=(double)x[25]-x[9];
  x[24]=(float)((double)x[8]+x[24]);
  x[25]=(float)((double)x[25]+x[9]);
  x[8]=(float)(r0*cPI3_8-r1*cPI1_8);
  x[9]=(float)(r1*cPI3_8+r0*cPI1_8);

  r0=(double)x[22]-x[6];
  r1=(double)x[7]-x[23];
  x[22]=(float)((double)x[6]+x[22]);
  x[23]=(float)((double)x[7]+x[23]);
  x[6]=(float)r1;
  x[7]=(float)r0;

  r0=(double)x[4]-x[20];
  r1=(double)x[5]-x[21];
  x[20]=(float)((double)x[20]+x[4]);
  x[21]=(float)((double)x[5]+x[21]);
  x[4]=(float)(r1*cPI1_8+r0*cPI3_8);
  x[5]=(float)(r1*cPI3_8-r0*cPI1_8);

  r0=(double)x[2]-x[18];
  r1=(double)x[3]-x[19];
  x[18]=(float)((double)x[18]+x[2]);
  x[19]=(float)((double)x[19]+x[3]);
  x[2]=(float)((r1+r0)*cPI2_8);
  x[3]=(float)((r1-r0)*cPI2_8);

  r0=(double)x[0]-x[16];
  r1=(double)x[1]-x[17];
  x[16]=(float)((double)x[16]+x[0]);
  x[17]=(float)((double)x[17]+x[1]);
  x[0]=(float)(r1*cPI3_8+r0*cPI1_8);
  x[1]=(float)(r1*cPI1_8-r0*cPI3_8);
  mdct_butterfly_16(x);
  mdct_butterfly_16(x+16);
}

/* 1003aa1b and 1003ab31 retain both differences until both rotations.
   Their numerical graphs are identical; first-stage trig stride is four. */
STIN void mdct_butterfly_generic(DATA_TYPE *T, DATA_TYPE *x,
                                 int points, int trigint){
  int offset,k;
  for(offset=(points>>1)-8;offset>=0;offset-=8){
    DATA_TYPE *x1=x+(points>>1)+offset;
    DATA_TYPE *x2=x+offset;
    for(k=6;k>=0;k-=2){
      double r0=(double)x1[k]-x2[k];
      double r1=(double)x1[k+1]-x2[k+1];
      x1[k]=(float)((double)x1[k]+x2[k]);
      x1[k+1]=(float)((double)x2[k+1]+x1[k+1]);
      x2[k]=(float)(r1*T[1]+r0*T[0]);
      x2[k+1]=(float)(r1*T[0]-r0*T[1]);
      T+=trigint;
    }
  }
}

STIN void mdct_butterfly_first(DATA_TYPE *T, DATA_TYPE *x, int points){
  mdct_butterfly_generic(T,x,points,4);
}

STIN void mdct_butterflies(mdct_lookup *init,
                             DATA_TYPE *x,
                             int points){

  DATA_TYPE *T=init->trig;
  int stages=init->log2n-5;
  int i,j;

  if(--stages>0){
    mdct_butterfly_first(T,x,points);
  }

  for(i=1;--stages>0;i++){
    for(j=0;j<(1<<i);j++)
      mdct_butterfly_generic(T,x+(points>>i)*j,points>>i,4<<i);
  }

  for(j=0;j<points;j+=32)
    mdct_butterfly_32(x+j);

}

void mdct_clear(mdct_lookup *l){
  if(l){
    if(l->trig)_ogg_free(l->trig);
    if(l->bitrev)_ogg_free(l->bitrev);
    memset(l,0,sizeof(*l));
  }
}

STIN void mdct_bitreverse(mdct_lookup *init, DATA_TYPE *x){
  int *bit=init->bitrev;
  DATA_TYPE *w0=x;
  DATA_TYPE *w1=x+(init->n>>1);
  DATA_TYPE *base=w1;
  DATA_TYPE *T=init->trig+init->n;
  do{
    int k;
    w1-=4;
    for(k=0;k<4;k+=2){
      DATA_TYPE *x0=base+bit[k];
      DATA_TYPE *x1=base+bit[k+1];
      float difference=(float)((double)x0[1]-x1[1]); /* ac8e / acf7 */
      double sum=(double)x1[0]+x0[0];
      float sum_slot=(float)sum; /* ac95 / acfe: FST32, retain live sum */
      double r2=sum*T[k]+(double)difference*T[k+1];
      double r3=(double)sum_slot*T[k+1]-(double)difference*T[k];
      float half_sum=(float)(((double)x1[1]+x0[1])*.5); /* acb7 / ad22 */
      double half_difference=((double)x0[0]-x1[0])*.5; /* acc1 / ad29 */
      w0[k]=(float)(r2+half_sum);
      w1[2-k]=(float)((double)half_sum-r2);
      w0[k+1]=(float)(r3+half_difference);
      w1[3-k]=(float)(r3-half_difference);
    }
    T+=4;
    bit+=4;
    w0+=4;
  }while(w0<w1);
}

void mdct_backward(mdct_lookup *init, DATA_TYPE *in, DATA_TYPE *out){
  int n=init->n;
  int n2=n>>1;
  int n4=n>>2;

  /* rotate */

  DATA_TYPE *iX = in+n2-7;
  DATA_TYPE *oX = out+n2+n4;
  DATA_TYPE *T  = init->trig+n4;

  do{
    oX         -= 4;
    oX[0]=(float)(-(double)iX[2]*T[3]-(double)iX[0]*T[2]);
    oX[1]=(float)((double)iX[0]*T[3]-(double)iX[2]*T[2]);
    oX[2]=(float)(-(double)iX[6]*T[1]-(double)iX[4]*T[0]);
    oX[3]=(float)((double)iX[4]*T[1]-(double)iX[6]*T[0]);
    if(iX-in<8)break;
    iX         -= 8;
    T          += 4;
  }while(iX>=in);

  iX            = in+n2-8;
  oX            = out+n2+n4;
  T             = init->trig+n4;

  do{
    T          -= 4;
    oX[0]=(float)((double)iX[4]*T[3]+(double)iX[6]*T[2]);
    oX[1]=(float)((double)iX[4]*T[2]-(double)iX[6]*T[3]);
    oX[2]=(float)((double)iX[2]*T[0]+(double)iX[0]*T[1]);
    oX[3]=(float)((double)iX[0]*T[0]-(double)iX[2]*T[1]);
    if(iX-in<8)break;
    iX         -= 8;
    oX         += 4;
  }while(iX>=in);

  mdct_butterflies(init,out+n2,n2);
  mdct_bitreverse(init,out);

  /* Final rotation, then exact binary32 copies/sign changes (no window). */

  {
    DATA_TYPE *oX1=out+n2+n4;
    DATA_TYPE *oX2=out+n2+n4;
    DATA_TYPE *iX =out;
    T             =init->trig+n2;

    do{
      oX1-=4;

      oX1[3]=(float)((double)iX[0]*T[1]-(double)iX[1]*T[0]);
      oX2[0]=(float)(-((double)iX[1]*T[1]+(double)iX[0]*T[0]));

      oX1[2]=(float)((double)iX[2]*T[3]-(double)iX[3]*T[2]);
      oX2[1]=(float)(-((double)iX[2]*T[2]+(double)iX[3]*T[3]));

      oX1[1]=(float)((double)iX[4]*T[5]-(double)iX[5]*T[4]);
      oX2[2]=(float)(-((double)iX[5]*T[5]+(double)iX[4]*T[4]));

      oX1[0]=(float)((double)iX[6]*T[7]-(double)iX[7]*T[6]);
      oX2[3]=(float)(-((double)iX[7]*T[7]+(double)iX[6]*T[6]));

      oX2+=4;
      iX    +=   8;
      T     +=   8;
    }while(iX<oX1);

    iX=out+n2+n4;
    oX1=out+n4;
    oX2=oX1;

    do{
      oX1-=4;
      iX-=4;

      oX2[0] = -(oX1[3] = iX[3]);
      oX2[1] = -(oX1[2] = iX[2]);
      oX2[2] = -(oX1[1] = iX[1]);
      oX2[3] = -(oX1[0] = iX[0]);

      oX2+=4;
    }while(oX2<iX);

    iX=out+n2+n4;
    oX1=out+n2+n4;
    oX2=out+n2;
    do{
      oX1-=4;
      oX1[0]= iX[3];
      oX1[1]= iX[2];
      oX1[2]= iX[1];
      oX1[3]= iX[0];
      iX+=4;
    }while(oX1>oX2);
  }
}

