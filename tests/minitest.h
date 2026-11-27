/**
 * @file minitest.h
 * @brief Micro-framework de tests, header-only, zéro dépendance.
 *
 * Utilisation :
 * @code
 *   #include "minitest.h"
 *
 *   static void test_addition(void) {
 *       MT_ASSERT_EQ_INT(2 + 2, 4);
 *   }
 *
 *   int main(void) {
 *       MT_SUITE("ma suite");
 *       MT_RUN(test_addition);
 *       return MT_SUMMARY();
 *   }
 * @endcode
 *
 * Un MT_ASSERT qui échoue affiche fichier:ligne et QUITTE la fonction de test
 * (return) : les tests suivants s'exécutent quand même. Le code de sortie du
 * programme est 0 si tout passe, 1 sinon (utilisé par `make test`).
 *
 * Les assertions ne sont pas thread-safe : ne les utiliser QUE dans le thread
 * principal du test (les threads workers remontent leurs résultats via des
 * variables relues après pthread_join).
 */
#ifndef PQ_TESTS_MINITEST_H
#define PQ_TESTS_MINITEST_H

#include <stdio.h>
#include <string.h>

#include "util/time_utils.h"

static int mt_tests_run = 0;
static int mt_tests_failed = 0;
static int mt_current_failed = 0;

#define MT_COLOR_RED   "\033[31m"
#define MT_COLOR_GREEN "\033[32m"
#define MT_COLOR_DIM   "\033[90m"
#define MT_COLOR_RESET "\033[0m"

/** Affiche le nom de la suite. */
#define MT_SUITE(name) printf("Suite : %s\n", (name))

/** Échec avec message libre (format printf). */
#define MT_FAIL(...)                                                           \
    do {                                                                       \
        printf("    " MT_COLOR_RED "échec" MT_COLOR_RESET " %s:%d : ", __FILE__, __LINE__); \
        printf(__VA_ARGS__);                                                   \
        printf("\n");                                                          \
        mt_current_failed = 1;                                                 \
        return;                                                                \
    } while (0)

/** Vérifie une condition booléenne. */
#define MT_ASSERT(cond)                                                        \
    do {                                                                       \
        if (!(cond)) {                                                         \
            MT_FAIL("%s", #cond);                                              \
        }                                                                      \
    } while (0)

/** Vérifie l'égalité de deux entiers (affiche les deux valeurs). */
#define MT_ASSERT_EQ_INT(actual, expected)                                     \
    do {                                                                       \
        long long mt_a_ = (long long)(actual);                                 \
        long long mt_e_ = (long long)(expected);                               \
        if (mt_a_ != mt_e_) {                                                  \
            MT_FAIL("%s == %lld, attendu %lld", #actual, mt_a_, mt_e_);        \
        }                                                                      \
    } while (0)

/** Vérifie qu'un pq_status_t vaut la valeur attendue (affiche les libellés). */
#define MT_ASSERT_STATUS(actual, expected)                                     \
    do {                                                                       \
        pq_status_t mt_a_ = (actual);                                          \
        pq_status_t mt_e_ = (expected);                                        \
        if (mt_a_ != mt_e_) {                                                  \
            MT_FAIL("%s -> \"%s\", attendu \"%s\"", #actual, pq_status_str(mt_a_), \
                    pq_status_str(mt_e_));                                     \
        }                                                                      \
    } while (0)

/** Vérifie l'égalité de deux chaînes. */
#define MT_ASSERT_EQ_STR(actual, expected)                                     \
    do {                                                                       \
        const char *mt_a_ = (actual);                                          \
        const char *mt_e_ = (expected);                                        \
        if (mt_a_ == NULL || mt_e_ == NULL || strcmp(mt_a_, mt_e_) != 0) {     \
            MT_FAIL("%s == \"%s\", attendu \"%s\"", #actual, mt_a_ ? mt_a_ : "(null)", \
                    mt_e_ ? mt_e_ : "(null)");                                 \
        }                                                                      \
    } while (0)

/** Exécute une fonction de test `void fn(void)` et affiche son résultat + sa durée. */
#define MT_RUN(fn) mt_run_test(#fn, fn)

static inline void mt_run_test(const char *name, void (*fn)(void))
{
    mt_current_failed = 0;
    mt_tests_run++;
    uint64_t t0 = time_now_ms();
    fn();
    uint64_t dt = time_now_ms() - t0;
    if (mt_current_failed) {
        mt_tests_failed++;
        printf("  " MT_COLOR_RED "✗" MT_COLOR_RESET " %s " MT_COLOR_DIM "(%llu ms)" MT_COLOR_RESET
               "\n",
               name, (unsigned long long)dt);
    } else {
        printf("  " MT_COLOR_GREEN "✓" MT_COLOR_RESET " %s " MT_COLOR_DIM "(%llu ms)" MT_COLOR_RESET
               "\n",
               name, (unsigned long long)dt);
    }
    fflush(stdout);
}

/** Affiche le bilan ; renvoie le code de sortie du programme. */
#define MT_SUMMARY() mt_summary()

static inline int mt_summary(void)
{
    printf("%d test(s), %d échec(s)\n", mt_tests_run, mt_tests_failed);
    return mt_tests_failed == 0 ? 0 : 1;
}

#endif /* PQ_TESTS_MINITEST_H */
