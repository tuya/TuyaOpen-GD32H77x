/**
 * @file ffsystem.c
 * @brief FatFs heap hooks for long-file-name support.
 *
 * @copyright Copyright (c) 2026 Tuya Inc. All Rights Reserved.
 */

#include "ff.h"
#include "FreeRTOS.h"

#if FF_USE_LFN == 3
void *ff_memalloc(UINT msize)
{
    return pvPortMalloc((size_t)msize);
}

void ff_memfree(void *mblock)
{
    vPortFree(mblock);
}
#endif
