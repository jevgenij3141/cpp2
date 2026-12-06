#include <iostream>

int total(int count) {
    int sum = 0;
    for (int value = 1; value <= count; ++value) sum += value;
    return sum;
}

int main() {
    std::cout << "Hello from Classic C++!\nSum: " << total(5) << '\n';
}
