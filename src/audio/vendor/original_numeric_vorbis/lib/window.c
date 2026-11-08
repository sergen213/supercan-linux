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

 function: window functions

 ********************************************************************/

#include <stddef.h>
#include <math.h>
#include <pthread.h>
#include "os.h"
#include "window.h"

/* Eight half-windows, lengths 32..4096; no allocator or teardown. */
static float window_storage[8160];
static const int window_offsets[8]={0,32,96,224,480,992,2016,4064};
static pthread_once_t window_once=PTHREAD_ONCE_INIT;

static void window_init(void){
  const float pi_half=0x1.921fb6p+0f; /* original 0x3fc90fdb */
  int id;
  for(id=0;id<8;id++){
    int i,length=32<<id;
    float *window=window_storage+window_offsets[id];
    for(i=0;i<length;i++){
      double argument=((i+.5)/(float)length)*(double)pi_half;
      double sine=sin(argument);
      /* Original retains sin in ST0: square and multiply at PC53, no R32. */
      double outer_argument=(sine*sine)*(double)pi_half;
      window[i]=(float)sin(outer_argument);
    }
  }
}

const float *_vorbis_window_get(int n){
  if(n<0 || n>=8)return NULL;
  pthread_once(&window_once,window_init);
  return window_storage+window_offsets[n];
}
