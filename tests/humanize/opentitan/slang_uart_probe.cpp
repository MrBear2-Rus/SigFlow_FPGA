#include <iostream>
#include <string>
#include <vector>

#include "slang/ast/Compilation.h"
#include "slang/ast/Symbol.h"
#include "slang/ast/symbols/CompilationUnitSymbols.h"
#include "slang/ast/symbols/InstanceSymbols.h"
#include "slang/driver/Driver.h"

int main(int argc, char** argv) {
    slang::driver::Driver driver;
    driver.addStandardArgs();

    if (!driver.parseCommandLine(argc, argv)) {
        std::cerr << "slang_uart_probe: command line parse failed\n";
        return 2;
    }
    if (!driver.processOptions()) {
        std::cerr << "slang_uart_probe: option processing failed\n";
        return 2;
    }
    if (!driver.parseAllSources()) {
        std::cerr << "slang_uart_probe: source parse failed\n";
        return 3;
    }

    auto compilation = driver.createCompilation();
    driver.reportCompilation(*compilation, /*quiet=*/true);
    const bool ok = driver.reportDiagnostics(/*quiet=*/false);

    const auto& root = compilation->getRoot();
    size_t topCount = root.topInstances.size();
    size_t packageCount = compilation->getPackages().size();
    std::cout << "slang_uart_probe: top_instances=" << topCount
              << " packages=" << packageCount
              << " syntax_trees=" << driver.syntaxTrees.size()
              << " ok=" << (ok ? "true" : "false") << "\n";
    for (const auto* inst : root.topInstances) {
        std::cout << "  top: " << inst->name << "\n";
    }
    for (const auto* pkg : compilation->getPackages()) {
        if (pkg && !pkg->name.empty() && pkg->name != "$unit") {
            std::cout << "  package: " << pkg->name << "\n";
        }
    }

    return (ok && topCount > 0) ? 0 : 1;
}
