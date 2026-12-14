// Whole-program sampling, for any game (see runtime/sampler.h): the calling
// thread is sampled from DrcSampleStart() to DrcSampleStop(), which writes
// the report by function to path. Plain C++03: the frontends include it.
// A development tool: built with DRC_DEV_TOOLS only (src/cpu/drc/README.md).
#ifndef DRC_SAMPLE_H
#define DRC_SAMPLE_H

bool DrcSampleStart(int interval_us);
void DrcSampleStop(const char* path);

#endif
