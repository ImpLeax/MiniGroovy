#pragma once

#include <filesystem>

#include "test_framework.hpp"

namespace minigroovy::test {

// Тести трансляції ПОЛІЗ -> CIL: точний код для фрагментів, а якщо в системі
// є асемблер ilasm (.NET Framework), то й збирання та виконання на CLR
// з порівнянням виводу з власною PSM.
void runCilTests(TestRunner& t);

// Приклади з каталогу examples на CLR: вивід має збігатися з PSM.
void runCilExampleTests(TestRunner& t, const std::filesystem::path& examplesDir);

}  // namespace minigroovy::test
