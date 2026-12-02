#ifndef COMMON_HPP
#define COMMON_HPP

#include <forward_list>
#include <unordered_set>
#include <cstdint>
#include <sstream>
#include <string>

template <typename T>
void removeListDuplicates(std::forward_list<T>& list) {
    std::unordered_set<T> seen;
    auto prev = list.before_begin();
    auto curr = list.begin();

    while (curr != list.end()) {
        if (seen.find(*curr) != seen.end()) {
            curr = list.erase_after(prev);
        } else {
            seen.insert(*curr);
            prev = curr;
            ++curr;
        }
    }
}

template <typename Container>
std::string containerToString(const Container& container, const std::string& delimiter) {
    std::ostringstream oss;
    auto it = std::begin(container);

    if (it != std::end(container)) {
        oss << *it;
        ++it;
    }

    for (; it != std::end(container); ++it) {
        oss << delimiter << *it;
    }

    return oss.str();
}

template <typename T>
void removeListItemsForInxs(std::forward_list<T>& lst, const std::forward_list<uint32_t>& inxs) {
    if (inxs.empty()) {
        return;
    }

    auto prev = lst.before_begin();
    auto curr = lst.begin();

    auto idx_it = inxs.begin(); // iterator over indexes to remove
    size_t i = 0;                  // current element index

    while (curr != lst.end() && idx_it != inxs.end()) {
        if (i == *idx_it) {
            // Remove current element
            curr = lst.erase_after(prev);
            ++idx_it; // move to next index to remove
        } else {
            ++prev;
            ++curr;
        }
        ++i;
    }
}

std::string genRandomDigits(size_t N);

std::string trimWhitespace(const std::string& str);

#endif // COMMON_HPP
