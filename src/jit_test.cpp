#include "blob.hpp"
#include "jit_func.hpp"
#include <cstring>
#include <vector>
#include <cstdio>

int main() {
    std::vector<std::uint8_t> tmp;
    JitFunction func;
    std::uint8_t *content = func.content;
    add_move_args(content);
    add_blob_template(content, templates::printchr, 'a');
    add_blob_template(content, templates::printchr, 'b');
    *content = 0xC3;
    content++;

    for (std::uint8_t *c=func.content; c < content; c++) {
        std::printf("0x%02X ", static_cast<unsigned int>(*c));
    }
    func.end();
    func.call(0, std::putchar, std::getchar); // nullptr은 주소 mock
}
