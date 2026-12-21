#include "android.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Android rasterizes raster text in RasterText.java; native.c blends it. */
static ZxJavaService *text;
static jmethodID draw;

void zx_raster_android_prepare(void *platform) {
  text = zx_java_service(platform, "com/ziran/modules/RasterText");
  JNIEnv *env = ((ZxAndroidContext *)platform)->env;
  jclass type = (*env)->GetObjectClass(env, text->object);
  draw = (*env)->GetMethodID(env, type, "draw",
                             "(Ljava/lang/String;Ljava/lang/String;FIIIIZIIII)[B");
  (*env)->DeleteLocalRef(env, type);
  if (!draw) {
    zx_error("invalid Android raster text service");
  }
}

/* Decodes UTF-8 into UTF-16; invalid bytes become U+FFFD. */
static jstring java_string(JNIEnv *env, const char *utf8) {
  size_t length = strlen(utf8);
  jchar *units = malloc((length + 1) * sizeof *units);
  if (!units) {
    return NULL;
  }
  size_t count = 0;
  const unsigned char *s = (const unsigned char *)utf8, *end = s + length;
  while (s < end) {
    uint32_t c = *s++;
    int extra = c < 0x80   ? 0
                : c < 0xc2 ? -1
                : c < 0xe0 ? 1
                : c < 0xf0 ? 2
                : c < 0xf5 ? 3
                           : -1;
    if (extra < 0) {
      units[count++] = 0xfffd;
      continue;
    }
    c &= extra == 3 ? 0x07 : extra == 2 ? 0x0f : extra == 1 ? 0x1f : 0x7f;
    int valid = 1;
    for (int i = 0; i < extra; i++) {
      if (s >= end || (*s & 0xc0) != 0x80) {
        valid = 0;
        break;
      }
      c = c << 6 | (*s++ & 0x3f);
    }
    if (!valid || (extra == 2 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) ||
        (extra == 3 && (c < 0x10000 || c > 0x10ffff))) {
      units[count++] = 0xfffd;
    } else if (c >= 0x10000) {
      c -= 0x10000;
      units[count++] = (jchar)(0xd800 | c >> 10);
      units[count++] = (jchar)(0xdc00 | (c & 0x3ff));
    } else {
      units[count++] = (jchar)c;
    }
  }
  jstring string = (*env)->NewString(env, units, (jsize)count);
  free(units);
  return string;
}

int zx_raster_text(unsigned char *coverage, const char *value, const char *family,
                   double size, int weight, int width, int height, int align, int fit,
                   int left, int top, int columns, int rows) {
  JNIEnv *env = NULL;
  if (!text ||
      (*text->vm)->GetEnv(text->vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
    return 0;
  }
  jstring java_value = java_string(env, value), java_family = java_string(env, family);
  jbyteArray pixels =
      java_value && java_family
          ? (*env)->CallObjectMethod(env, text->object, draw, java_value, java_family,
                                     (jfloat)size, (jint)weight, (jint)width,
                                     (jint)height, (jint)align, (jboolean)(fit != 0),
                                     (jint)left, (jint)top, (jint)columns, (jint)rows)
          : NULL;
  int rendered = 0;
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
  } else if (pixels && (*env)->GetArrayLength(env, pixels) == (jsize)columns * rows) {
    (*env)->GetByteArrayRegion(env, pixels, 0, (jsize)columns * rows,
                               (jbyte *)coverage);
    rendered = 1;
  }
  if (pixels) {
    (*env)->DeleteLocalRef(env, pixels);
  }
  if (java_family) {
    (*env)->DeleteLocalRef(env, java_family);
  }
  if (java_value) {
    (*env)->DeleteLocalRef(env, java_value);
  }
  return rendered;
}
