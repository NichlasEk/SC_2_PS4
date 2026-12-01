#ifndef MESSIAH_SCENE_GPU_H
#define MESSIAH_SCENE_GPU_H
#include <stddef.h>
typedef struct {
  float position[4], uv[2], color[3], offset[3];
} SceneVertex;
typedef struct SceneGpu SceneGpu;
typedef struct {
  unsigned width, height;
  const unsigned char *rgba;
  int linear_clamp;
} SceneTexture;
typedef struct {
  unsigned first, count, texture, blend;
} SceneBatch;
SceneGpu *scene_gpu_create(size_t vertices, const SceneTexture *textures,
                           size_t texture_count);
int scene_gpu_update_texture(SceneGpu *,unsigned material,const unsigned char *rgba);
int scene_gpu_release_textures(SceneGpu *,unsigned first,size_t count);
int scene_gpu_add_textures(SceneGpu *,const SceneTexture *,size_t count,unsigned *first);
void scene_gpu_draw(SceneGpu *, const SceneVertex *, size_t count,
                    const SceneBatch *batches, size_t batch_count, size_t first_overlay);
void scene_gpu_capture(SceneGpu *, const char *path);
void scene_gpu_destroy(SceneGpu *);
#endif
