#include "metrics.h"
#include "test_framework.h"

EV_TEST(test_nearest_rank) {
    int64_t sorted[100];
    for (int i = 0; i < 100; ++i) sorted[i] = (i + 1) * 1000;
    EV_ASSERT_EQ_INT(percentile(sorted, 100, 50), 50000);
    EV_ASSERT_EQ_INT(percentile(sorted, 100, 95), 95000);
    EV_ASSERT_EQ_INT(percentile(sorted, 100, 99), 99000);
    EV_ASSERT_EQ_INT(percentile(sorted, 100, 100), 100000);
}

EV_TEST(test_small_samples) {
    const int64_t sorted[] = {10, 20, 20, 40, 5000};
    EV_ASSERT_EQ_INT(percentile(NULL, 0, 50), -1);
    EV_ASSERT_EQ_INT(percentile(sorted, 1, 99), 10);
    EV_ASSERT_EQ_INT(percentile(sorted, 5, 50), 20);
    EV_ASSERT_EQ_INT(percentile(sorted, 5, 95), 5000);
    EV_ASSERT_EQ_INT(percentile(sorted, 5, 101), -1);
}

int main(void) {
    EV_RUN_TEST(test_nearest_rank);
    EV_RUN_TEST(test_small_samples);
    EV_TEST_SUMMARY();
}
