/**
 * Compares transposes with a direct evaluation where an extent, a stride or an offset is larger
 * than INT_MAX, although every size that is passed to HPTT fits in an int.
 *
 * A case allocates at most 45 GB and touches at most 27 GB of it.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../include/hptt.h"
#include "layout.h"

static_assert(sizeof(size_t) >= 8, "the tensors of this test need a 64-bit address space");

struct Case
{
   const char *name;
   Ints perm, size, outerSizeA, outerSizeB;
   std::vector<int> numThreads;
   hptt::SelectionMethod method;
};

// The offset of the n-th element of the tensor, with the first index running fastest
static size_t offset(size_t n, const Ints &size, const std::vector<size_t> &stride)
{
   size_t off = 0;
   for(size_t i=0; i < size.size(); ++i){
      off += n % size[i] * stride[i];
      n /= size[i];
   }
   return off;
}

// Elements that are a power of 2 apart have different values. A value is an integer from 1 to
// 2^21, so three times the value is exact in a float.
static float value(size_t n)
{
   return (float) ((n * UINT64_C(0x9E3779B97F4A7C15) >> 43) + 1);
}

// The number of elements of B that are not factor * A
static size_t countErrors(const Case &c, const std::vector<size_t> &strideB, const float *B, float factor)
{
   const int64_t total = product(c.size);
   size_t errors = 0;
#ifdef _OPENMP
#pragma omp parallel for reduction(+:errors)
#endif
   for(int64_t n=0; n < total; ++n)
      errors += B[offset(n, c.size, strideB)] != factor * value(n);
   return errors;
}

enum Mode
{
   PLAIN,
   CONJ,   // conjugates A, which does not change real numbers, but uses other loops
   REGION, // calls execute_expert() from a parallel region, where each thread computes its share,
           // and without streaming stores, which uses other loops
   NUM_MODES
};

// Returns false, without executing the plan, if the parallel region gets fewer threads than the
// plan has. The shares of the missing threads would not be computed.
template<bool betaIsZero>
static bool execute(hptt::Transpose<float> &plan, float alpha, Mode mode)
{
   plan.setAlpha(alpha);
   plan.setBeta(betaIsZero ? 0.f : 1.f);
   plan.setConjA(mode == CONJ);
   if( mode != REGION ){
      plan.execute();
      return true;
   }
   const int numThreads = plan.getNumThreads();
   bool enoughThreads = numThreads == 1;
#ifdef _OPENMP
#pragma omp parallel num_threads(numThreads)
#endif
   {
#ifdef _OPENMP
#pragma omp single
      enoughThreads = omp_get_num_threads() == numThreads;
#endif
      if( enoughThreads )
         plan.execute_expert<false, false, betaIsZero>();
   }
   return enoughThreads;
}

// Returns the number of checks with errors, and adds the number of checks without enough threads
// to incomplete
static int check(const Case &c, int &incomplete)
{
   const std::vector<size_t> strideA = strides(c.outerSizeA, false);
   const std::vector<size_t> strideOuterB = strides(c.outerSizeB, false);
   std::vector<size_t> strideB(c.perm.size()); // in the order of the indices of A
   for(size_t i=0; i < c.perm.size(); ++i)
      strideB[c.perm[i]] = strideOuterB[i];

   // Large blocks from calloc() take memory only where they are touched
   float *A = (float*) calloc(product(c.outerSizeA), sizeof(float));
   float *B = (float*) calloc(product(c.outerSizeB), sizeof(float));
   if( A == nullptr || B == nullptr ){
      printf("[ERROR] %s: not enough memory\n", c.name);
      free(A);
      free(B);
      return 1;
   }
   const int64_t total = product(c.size);
#ifdef _OPENMP
#pragma omp parallel for
#endif
   for(int64_t n=0; n < total; ++n)
      A[offset(n, c.size, strideA)] = value(n);

   int failed = 0;
   for(int numThreads : c.numThreads){
      auto plan = hptt::create_plan(c.perm.data(), (int) c.perm.size(),
            1.f, A, c.size.data(), c.outerSizeA.data(),
            0.f, B, c.outerSizeB.data(), c.method, numThreads);
      for(int mode=0; mode < NUM_MODES; ++mode){
         size_t errors = 0;
         bool executed = execute<true>(*plan, 1.f, (Mode) mode);
         if( executed ){
            errors += countErrors(c, strideB, B, 1.f);
            executed = execute<false>(*plan, 2.f, (Mode) mode);
         }
         if( executed )
            errors += countErrors(c, strideB, B, 3.f);
         printf("%s, numThreads=%d mode=%d: %zu errors%s\n", c.name, numThreads, mode, errors,
               executed ? "" : ", not completed because of too few threads");
         incomplete += !executed;
         fflush(stdout);
         failed += errors > 0;
      }
   }
   free(A);
   free(B);
   return failed;
}

int main()
{
   // The product of the sizes 65535 and 34017 is INT_MAX + 81820448. With 32 threads, the last
   // thread starts above INT_MAX. In a loop over the first index of A or B, HPTT splits it into
   // whole blocks of 32, a half block, a quarter block and single elements, if the first index
   // moves and registers have 256 bits.
   const Case cases[] = {
      {"all indices merge", {0,1},
         {65535,34017}, {65535,34017}, {65535,34017}, {1,32}, hptt::ESTIMATE},
      {"two loops, the inner one is long", {0,1,2},
         {65535,34017,1}, {65535,34017,1}, {65535,34018,2}, {1}, hptt::ESTIMATE},
      {"two loops, large stride in A", {0,1},
         {2,65537}, {65536,65537}, {2,65537}, {1,4}, hptt::ESTIMATE},
      {"two loops, large stride in B", {0,1},
         {2,65537}, {2,65537}, {65536,65537}, {1,4}, hptt::ESTIMATE},
      {"reordered, the outer loop is long", {2,0,1},
         {65535,34017,1}, {65535,34017,1}, {2,65535,34017}, {1,32}, hptt::ESTIMATE},
      {"reordered, auto-tuned", {2,0,1},
         {65535,34017,1}, {65535,34017,1}, {2,65535,34017}, {32}, hptt::MEASURE},
      {"reordered, the inner loop is long", {1,2,0},
         {1,65535,34017}, {2,65535,34017}, {65535,34017,1}, {1,32}, hptt::ESTIMATE},
      {"reordered, a loop over neither first index is long", {3,1,2,0},
         {1,65535,34017,1}, {1,65535,34017,2}, {1,65535,34017,2}, {32}, hptt::ESTIMATE},
      {"the first index stays first and is long", {0,1,3,2},
         {65535,34017,1,1}, {65535,34017,1,1}, {65535,34017,2,2}, {1}, hptt::ESTIMATE},
      {"the first index stays first, another loop is long", {0,3,1,2},
         {1,65535,34017,1}, {2,65535,34017,2}, {1,1,65535,34017}, {32}, hptt::ESTIMATE},
   };
   int failed = 0, incomplete = 0;
   for(const Case &c : cases)
      failed += check(c, incomplete);

   // The first two indices merge to an extent of 2^32, which is 0 as an int. Creating the plan
   // divides by the number of blocks in that extent. A division by zero stops the program on x86.
   // On ARM it goes unnoticed, but -fsanitize=undefined reports it. The tensors take 64 GiB each,
   // so the plan is not executed.
   const int perm[] = {0,1,3,2}, size[] = {65536,65536,2,2};
   hptt::create_plan(perm, 4, 1.f, (const float*) nullptr, size, nullptr, 0.f, (float*) nullptr, nullptr,
         hptt::ESTIMATE, 4);

   if( failed > 0 ){
      printf("[ERROR] %d checks have failed.\n", failed);
      return 1;
   }
   if( incomplete > 0 )
      printf("[SUCCESS] No errors, but %d checks were not completed because of too few threads.\n", incomplete);
   else
      printf("[SUCCESS] All tests have passed.\n");
   return 0;
}
