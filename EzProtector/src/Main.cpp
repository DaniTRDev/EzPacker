#include "Core/Version.h"
#include <iostream>

int main()
{
    std::cout << "ez-protect (EzProtector) v" << EzProtector::getVersionString() << "\n";
    return 0;
}
