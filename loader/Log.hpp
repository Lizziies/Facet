#pragma once

#include <string_view>

namespace loaderlog {

void open();
void close();
void info(std::string_view msg);
void warn(std::string_view msg);
void error(std::string_view msg);

}
