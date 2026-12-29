// itchgen: writes a deterministic synthetic ITCH 5.0 capture.
#include <cstdio>
#include <fstream>

#include "cli.hpp"
#include "itchbook/generator.hpp"

int main(int argc, char** argv) {
  cli::Args args(argc, argv);
  if (args.flag("--help") || args.flag("-h")) {
    std::puts(
        "usage: itchgen [--symbols N] [--messages N] [--seed N] -o FILE\n"
        "\n"
        "Writes a synthetic NASDAQ ITCH 5.0 capture in BinaryFILE framing.\n"
        "  --symbols N    number of instruments (default 8)\n"
        "  --messages N   order-flow messages to generate (default 1000000)\n"
        "  --seed N       RNG seed; the same seed gives the same file (default 42)\n"
        "  -o FILE        output path");
    return 0;
  }

  itchbook::GeneratorOptions options;
  options.symbols = static_cast<std::uint32_t>(args.number("--symbols", options.symbols));
  options.messages = args.number("--messages", options.messages);
  options.seed = args.number("--seed", options.seed);
  const std::string output = args.value("-o", "");
  if (output.empty()) {
    std::fputs("error: an output path is required (-o FILE)\n", stderr);
    return 2;
  }

  const itchbook::GeneratedFeed feed = itchbook::generate_feed(options);

  std::ofstream file(output, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char*>(feed.data.data()),
             static_cast<std::streamsize>(feed.data.size()));
  if (!file) {
    std::fprintf(stderr, "error: cannot write %s\n", output.c_str());
    return 1;
  }

  std::printf("wrote %s: %llu messages, %zu bytes, %zu symbols, digest %016llx\n", output.c_str(),
              static_cast<unsigned long long>(feed.messages), feed.data.size(), feed.symbols.size(),
              static_cast<unsigned long long>(feed.digest));
  return 0;
}
