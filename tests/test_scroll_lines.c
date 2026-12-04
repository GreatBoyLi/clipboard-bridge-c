#include "scroll_lines.h"
#include "scroll_restore.h"
#include <limits.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
static unsigned actual;
static int calls,fail;
static int set_mock(unsigned value,void *ctx) {
 (void)ctx;++calls;if(fail) return -1;actual=value;return 0;
}
int main(void) {
 /* 提高后的线性映射：<=1.4 为 1 行，>=3.8 为 5 行（约 1.7/2.3/2.9/3.5 升档）。 */
 assert(cb_lines_linear(0)==1);
 assert(cb_lines_linear(.8)==1);
 assert(cb_lines_linear(1.4)==1);
 assert(cb_lines_linear(1.69)==1);
 assert(cb_lines_linear(1.71)==2);
 assert(cb_lines_linear(2.0)==2);
 assert(cb_lines_linear(2.6)==3);
 assert(cb_lines_linear(3.2)==4);
 assert(cb_lines_linear(3.8)==5);
 assert(cb_lines_linear(10)==5);
 assert(cb_lines_linear(NAN)==0);
 assert(cb_lines_linear(-1)==0);
 for(int i=1;i<=5000;++i) {
  double speed=(double)i/1000;
  assert(cb_lines_linear(speed)>=cb_lines_linear(speed-.001));
  assert(cb_lines_linear(speed)>=1 && cb_lines_linear(speed)<=5);
 }
 cb_lines_filter f={0};
 assert(cb_lines_update(&f,.08,100)==1);
 assert(cb_lines_update(&f,3.8,150)==1); /* 最多每 200ms 切换一次 */
 assert(cb_lines_update(&f,3.8,300)==5);
 f=(cb_lines_filter){0};assert(cb_lines_update(&f,2.0,100)==2);
 assert(cb_lines_update(&f,1.69,400)==2); /* 阈值附近滞回，不来回切回 1 */
 assert(cb_lines_update(&f,.8,700)==1);
 /* 实机普通滚动速度全程保持 1 行，只有明显快速滑动才升档。 */
 f=(cb_lines_filter){0};
 assert(cb_lines_update(&f,.039,100)==1);
 assert(cb_lines_update(&f,.209,400)==1);
 assert(cb_lines_update(&f,.5,700)==1);
 assert(cb_lines_update(&f,.8,1000)==1);
 assert(cb_lines_update(&f,1.2,1300)==1);
 assert(cb_lines_update(&f,1.4,1600)==1);
 assert(cb_lines_update(&f,1.75,1900)==1);
 assert(cb_lines_update(&f,1.8,2100)==2);
 assert(cb_lines_update(&f,3.8,2400)==5);
 cb_lines_lease lease={0};
 cb_lines_renew(&lease,5,100);
 assert(cb_lines_desired(&lease,100)==5);
 assert(cb_lines_desired(&lease,1299)==5);
 assert(cb_lines_desired(&lease,1300)==0); /* 卡死/断网独立超时 */
 cb_lines_renew(&lease,0,400);
 assert(cb_lines_desired(&lease,400)==0);
 /* 同一目标不重复广播；租约结束、退出、断线均走同一个恢复入口。 */
 cb_scroll_owner owner={3,3};actual=3;calls=0;
 assert(cb_scroll_apply(&owner,1,set_mock,NULL)==0 && actual==1);
 assert(cb_scroll_apply(&owner,1,set_mock,NULL)==0 && calls==1);
 assert(cb_scroll_apply(&owner,5,set_mock,NULL)==0 && actual==5);
 assert(cb_scroll_apply(&owner,0,set_mock,NULL)==0 && actual==3);
 owner=(cb_scroll_owner){UINT_MAX,UINT_MAX};actual=UINT_MAX;
 assert(cb_scroll_apply(&owner,1,set_mock,NULL)==0);
 fail=1;assert(cb_scroll_apply(&owner,0,set_mock,NULL)<0 && owner.applied==1);
 fail=0;assert(cb_scroll_apply(&owner,0,set_mock,NULL)==0 && actual==UINT_MAX);
 owner=(cb_scroll_owner){0,0};
 assert(cb_scroll_apply(&owner,5,set_mock,NULL)==0);
 assert(cb_scroll_apply(&owner,0,set_mock,NULL)==0 && actual==0);
 assert(cb_scroll_apply(&owner,6,set_mock,NULL)<0);
 puts("System scroll line mapping, lease and restoration tests passed");
}
