// The translation unit whose AST the allow list test reads. It calls each public form of the ported headers,
// so every template of them has an instance that the test can see.
#include <cbor/item_size.hpp>
#include <cbor/sequence.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>

std::size_t every_public_form_of_the_ported_headers(std::string_view const encoded)
{
    std::size_t sizes = cbor::item_size(encoded).value_or(0);
    sizes += cbor::item_size(std::as_bytes(std::span(encoded))).value_or(0);
    auto const owner = std::make_shared<std::string const>(encoded);
    cbor::sequence const owned(owner);
    cbor::sequence const viewed(owner, std::string_view(*owner));
    for (cbor::sequence const &s : {owned, viewed}) {
        auto item = s.begin();
        cbor::sequence::iterator const at_end;
        while (item != s.end() && !s.empty()) {
            sizes += (*item).value_or(at_end.encoded()).size() + item.encoded().size();
            ++item;
            item++;
        }
    }
    return sizes;
}
