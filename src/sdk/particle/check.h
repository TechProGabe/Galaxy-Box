// SPDX-License-Identifier: GPL-3.0-or-later
// For the tests: NULL, or what is wrong with a converted .jpc of `size` bytes. `where` gets the place in the file.
// The game calls gxb_check_particles() (JPAResource.hpp), which finds the size and ends in a crash report.
#pragma once
const char* gxb_particles_fault(const void* jpc, unsigned size, unsigned* where);
