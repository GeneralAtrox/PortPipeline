#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void *narration_create(ID3D11Device *device);
void narration_destroy(void *renderer);
int narration_prepare(void *renderer, ID3D11RenderTargetView *view, const unsigned rect[4]);
int narration_render(void *renderer, ID3D11DeviceContext *context, ID3D11RenderTargetView *view,
                     const unsigned rect[4], const float alpha[5]);
#ifdef __cplusplus
}
#endif
