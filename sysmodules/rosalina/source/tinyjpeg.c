// スクリーンショットを JPEG で保存するための tiny_jpeg（include/tiny_jpeg.h）の実装
// （画素は menus.c の tje_custom_pixel で、画面から 8 行ずつ変換してわたす）
#define NDEBUG
#define TJE_IMPLEMENTATION
#define TJE_CUSTOM_PIXEL
#include "tiny_jpeg.h"
