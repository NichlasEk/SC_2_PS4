/* Serialize this app's flips until the display confirms their serial.
 * The local ICD ignores the helper's error return; fail closed on an error. */
#include <gnm_helpers.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <stdio.h>
#include <stdlib.h>
static GnmVideoOut *display;
static int64_t serial;
static void fail(const char *stage, int code) {
  fprintf(stderr, "VideoOut %s: %d\n", stage, code);
  exit(1);
}
void scene_ps4_image_ready(unsigned index) {
  if (!display)
    return;
  OrbisVideoOutFlipStatus status = {0};
  int rc = sceVideoOutGetFlipStatus(display->handle, &status);
  if (rc)
    fail("status", rc);
  /* Every earlier presentation already completed, so only the current
   * scanout remains unavailable. Never render into it on an ICD regression. */
  if (status.currentBuffer == (int)index)
    fail("acquired active scanout", (int)index);
}
GnmError __wrap_sceGnmVideoOutSubmitFlipAndWait(GnmVideoOut *out,
                                                uint32_t index, int64_t ignored,
                                                int32_t mode) {
  (void)ignored;
  if (!out || out->handle < 0 || index >= out->numbuffers ||
      (display && display != out))
    fail("invalid owner", -1);
  display = out;
  int64_t wanted = ++serial;
  int rc = sceVideoOutSubmitFlip(out->handle, (int)index, mode, wanted);
  if (rc)
    fail("submit", rc);
  uint64_t deadline = sceKernelGetProcessTime() + 2000000;
  for (;;) {
    OrbisVideoOutFlipStatus status = {0};
    rc = sceVideoOutGetFlipStatus(out->handle, &status);
    if (rc)
      fail("status", rc);
    if (status.flipArg == wanted && status.currentBuffer == (int)index)
      break;
    if (sceKernelGetProcessTime() >= deadline)
      fail("timeout", -1);
    sceKernelUsleep(1000);
  }
  out->frame++;
  out->currentbuffer = (index + 1) % out->numbuffers;
  return GNM_ERROR_OK;
}
