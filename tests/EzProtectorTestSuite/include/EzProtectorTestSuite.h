#ifndef EZPROTECTOR_TEST_SUITE_H
#define EZPROTECTOR_TEST_SUITE_H

#include "gtest/gtest.h"

class EzProtectorTestSuite : public ::testing::Test
{
  protected:
    void SetUp() override {}
    void TearDown() override {}
};

#endif // EZPROTECTOR_TEST_SUITE_H
