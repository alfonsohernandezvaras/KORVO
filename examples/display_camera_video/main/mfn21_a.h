#ifndef MFN21_A_H
#define MFN21_A_H
#include <stdint.h>
#include <stdio.h>
#include <math.h>
static inline int mfn21_a_run(void) {
    const int values[][2]={{127,127},{-128,-128},{-128,127},{0,127},{1,-1}};
    const int32_t expected[]={8258048,8388608,-8323072,0,-512};
    int ok=0;
    for(int t=0;t<5;t++) {
        volatile int8_t a=(int8_t)values[t][0], b=(int8_t)values[t][1];
        int32_t dot=0, aa=0, bb=0;
        for(int i=0;i<512;i++){int32_t x=a,y=b;dot+=x*y;aa+=x*x;bb+=y*y;}
        double na=sqrt((double)aa),nb=sqrt((double)bb);
        int pass=dot==expected[t] && fabs(na-fabs((double)a)*sqrt(512.0))<1e-9 && fabs(nb-fabs((double)b)*sqrt(512.0))<1e-9;
        printf("MFN21-A %d dot=%ld aa=%ld bb=%ld normA=%.9f normB=%.9f %s\n",t+1,(long)dot,(long)aa,(long)bb,na,nb,pass?"OK":"FAIL");ok+=pass;
    }
    printf("MFN21-A: %d/5 OK\n",ok);return ok==5?0:1;
}
#endif
