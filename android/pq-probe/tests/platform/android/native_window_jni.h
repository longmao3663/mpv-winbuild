/* Host-only WSI contract double. Never included in the Android build. */
#include <jni.h>
#include <stdint.h>
typedef struct ANativeWindow { int32_t dataspace; } ANativeWindow;
static inline int32_t ANativeWindow_getBuffersDataSpace(ANativeWindow *w) { return w->dataspace; }
static inline int32_t ANativeWindow_getWidth(ANativeWindow *w) { (void)w; return 321; }
static inline int32_t ANativeWindow_getHeight(ANativeWindow *w) { (void)w; return 187; }
static inline ANativeWindow *ANativeWindow_fromSurface(JNIEnv *e,jobject s) { (void)e; (void)s; return NULL; }
static inline void ANativeWindow_release(ANativeWindow *w) { (void)w; }
