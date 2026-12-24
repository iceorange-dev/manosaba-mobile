// What a uniform binding reads at a point of the replay. Draws copy the uniform ranges they bind, so UpdateUniformBuffer can write guest memory at
// once. Only what GPU buffer copies write needs care: the bytes of a copy of the same submission, which has not run yet, are laid over the memory's; one
// of an earlier submission is waited for
#pragma once
#include <stdbool.h>
#include <stdint.h>

void un_begin(void);                                           // a submission starts
bool un_update(uint64_t dst, const void *data, uint64_t n);    // true: written; false: a copy touches the range, the backend copies in GPU order
void un_copied(const void *src, uint64_t dst, uint64_t n);     // a GPU buffer copy was recorded; src stays readable until the submission ends
void un_read(uint64_t addr, uint64_t n, void *out);
