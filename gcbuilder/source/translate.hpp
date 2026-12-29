// Recompiles a disc's executable into folder. A file of its own so that the home screen builds without the translator.
#pragma once
#include <functional>
#include <string>

bool translate(const std::string& id, const std::string& disc, const std::string& folder,
               const std::function<void(double)>& progress, std::string& error);
