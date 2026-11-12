/* host_ctl_stubs.h -- the few Main_MiSTer calls s573ctl.cpp makes, for the host
 * test (test_s573ctl.cpp), which implements them. */
#ifndef HOST_CTL_STUBS_H
#define HOST_CTL_STUBS_H
#include <stdint.h>
#include <stdio.h>
uint32_t    user_io_status_get(const char *opt, int ex = 0);
void        set_ovr_buttons(char *s, int type);
struct fileTYPE { FILE *filp; long long size; };
int         FileOpen(fileTYPE *file, const char *name, char mute = 0);
int         FileSeek(fileTYPE *file, long long offset, int origin);
int         FileReadAdv(fileTYPE *file, void *pBuffer, int length, int failres = 0);
int         FileClose(fileTYPE *file);
char        is_menu();
void        s573_input_maps_reload(void);
int         s573_core_is_573(void);
#endif
