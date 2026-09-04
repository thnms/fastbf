#include "blob.hpp"
#include "jit_func.hpp"
#include <cstring>
#include <vector>
#include <cstdio>

int main() {
    std::vector<std::uint8_t> tmp;
    add_blob_template(tmp, templates::printchr, 'a');
    for (std::uint8_t e : tmp) {
        std::printf("0x%X ", e);
    }

    JitFunction func;
    memcpy(func.content, tmp.data(), func.get_size());
    func.end();
    func.call(std::putchar);
}
