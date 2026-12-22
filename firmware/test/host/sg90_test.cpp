#include "sg90.h"
static_assert(sg90_us(1,460)==1500 && sg90_us(2,665)==1500);
static_assert(sg90_us(1,380)==1639 && sg90_us(1,540)==1361);
static_assert(sg90_us(2,716)==1411);
static_assert(sg90_us(1,0)==1639 && sg90_us(1,1023)==1361);
static_assert(sg90_us(2,0)==1550 && sg90_us(2,1023)==1278);
static_assert(!sg90_change(1500,1502) && !sg90_change(1500,1494));
static_assert(sg90_change(1500,1507) && sg90_change(1500,1493));
static_assert(sg90_change(1503,1500) && !sg90_change(1500,1500));
int main(){
 for(int id=1;id<=2;++id)for(int v=1;v<=1023;++v)
   if(sg90_us(id,v)>sg90_us(id,v-1))return 1;
}
