#pragma once
#include "../ext/tinyexpr/tinyexpr.h"
#include <string>

// tinyexpr recursively optimizes, evaluates and destroys the parse tree.
// Automatic previews run on the UI stack, including Windows' small stack.
inline constexpr size_t maxPreviewExpression = 512;

inline double previewExpression(const std::string& expression, int* error)
{
    if (expression.size() > maxPreviewExpression || expression.find('\0') != std::string::npos)
    {
        *error = 1;
        return 0;
    }
    return te_interp(expression.c_str(), error);
}
