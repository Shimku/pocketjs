/* Host check of fastcmp.c against the host FPU:
 *   cc -O2 fastcmp_test.c -o /tmp/fastcmp_test -lm && /tmp/fastcmp_test */
#define __aeabi_fcmpun my_fcmpun
#define __aeabi_fcmpeq my_fcmpeq
#define __aeabi_fcmplt my_fcmplt
#define __aeabi_fcmple my_fcmple
#define __aeabi_fcmpgt my_fcmpgt
#define __aeabi_fcmpge my_fcmpge
#define __aeabi_dcmpun my_dcmpun
#define __aeabi_dcmpeq my_dcmpeq
#define __aeabi_dcmplt my_dcmplt
#define __aeabi_dcmple my_dcmple
#define __aeabi_dcmpgt my_dcmpgt
#define __aeabi_dcmpge my_dcmpge
#include <stdint.h>
#include <string.h>
#include "fastcmp.c"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
static uint64_t s=88172645463325252ull; static uint64_t rnd(){s^=s<<13;s^=s>>7;s^=s<<17;return s;}
int main(){
  float fs[]={0.f,-0.f,1.f,-1.f,INFINITY,-INFINITY,NAN,-NAN,1e-45f,-1e-45f,3.4e38f,-3.4e38f,0.5f,2.f};
  double ds[]={0.,-0.,1.,-1.,INFINITY,-INFINITY,NAN,-NAN,5e-324,-5e-324,1.7e308,-1.7e308,0.5,2.};
  long bad=0,n=0;
  for(long i=0;i<20000000;i++){
    float a,b; double c,d; uint32_t u=rnd(),v=rnd(); uint64_t w=rnd(),x=rnd();
    if(i<196){a=fs[i%14];b=fs[i/14];c=ds[i%14];d=ds[i/14];}
    else { if(i&1){v=u+(int)(rnd()%5)-2;x=w+(int)(rnd()%5)-2;} memcpy(&a,&u,4);memcpy(&b,&v,4);memcpy(&c,&w,8);memcpy(&d,&x,8);}
    n++;
    bad+= my_fcmpun(a,b)!=(isnan(a)||isnan(b)); bad+=my_fcmpeq(a,b)!=(a==b); bad+=my_fcmplt(a,b)!=(a<b);
    bad+=my_fcmple(a,b)!=(a<=b); bad+=my_fcmpgt(a,b)!=(a>b); bad+=my_fcmpge(a,b)!=(a>=b);
    bad+= my_dcmpun(c,d)!=(isnan(c)||isnan(d)); bad+=my_dcmpeq(c,d)!=(c==d); bad+=my_dcmplt(c,d)!=(c<d);
    bad+=my_dcmple(c,d)!=(c<=d); bad+=my_dcmpgt(c,d)!=(c>d); bad+=my_dcmpge(c,d)!=(c>=d);
  }
  printf("cases %ld mismatches %ld\n",n,bad); return bad!=0;
}
