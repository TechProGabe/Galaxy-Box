// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws one picture a second time, from the same memory, with the model that painter.cpp has to agree with: tests/nv2a/picture.h.
// It stops the program at anything that it doesn't know.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

class Second {
  public:
    explicit Second(const uint8_t* memory);  // the console's 64 MB
    ~Second();
    void method(uint32_t at, uint32_t v, bool library);  // all of them, from the start on
    void begin();                                        // before the picture's first method
    bool is_on() const;
    void counted(uint32_t pixels);                       // what the painter says to GET_REPORT: end() tells whether both counted the same
    std::string end(uint32_t surface);                   // how much the two differ, in words

  private:
    struct Model;
    std::unique_ptr<Model> model_;
};
