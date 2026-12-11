#pragma once

// Fork extension: the exact build of this fork ("git describe", e.g. "v13.5-yota3", "v13.5-yota3-2-gabcdef12-dirty").
// Empty when git was not available at build time. Defined in fork_revision.c only, so that the Makefile rebuilds
// a single file when the value changes.
extern const char forkRevision[];
