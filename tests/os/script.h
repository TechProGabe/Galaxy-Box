// SPDX-License-Identifier: GPL-3.0-only
#pragma once

int script_main(int argc, char** argv);    // script SEED STEPS OUTPUT
void script_in_interrupt(long number);     // what an interrupt does
void script_idle(long);                    // the same when every thread waits: something that gets them going again
void script_interrupt(long number);        // from the machine: an interrupt right now, back when the thread has the CPU again
bool script_ready();  // can any thread run?
