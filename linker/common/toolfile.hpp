#pragma once
#include <string>

// The files of linkpygen and linkpytypes.

// Whether `a` and `b` name one file, or would once created.
bool same_file(const std::string &a, const std::string &b);
// A fresh directory for `tool` under $TMPDIR (or /tmp), "" when none could be made.
std::string make_workdir(const std::string &tool);
// `built` copied beside `out` under a temporary name and renamed over it, so
// `out` is either the whole library or absent. "" on success, else the error.
std::string install(const std::string &built, const std::string &out);
