/**
 * Compares hptt::create_plan() with a direct evaluation of
 * B_{perm(i)} = alpha * op(A_i) + beta * B_{perm(i)}, for tensors inside larger
 * allocations (outer sizes) and for auto-tuned plans.
 *
 * Every element of B's allocation is checked, and so is a margin on both sides of it.
 * The elements of the tensors are small integers, so the results are exact and compared
 * with ==. The rest of A is NaN, so that execute() gives a wrong result if it reads it.
 */

#include <algorithm>
#include <cassert>
#include <complex>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

#include "../include/hptt.h"

typedef std::vector<int> Ints;

struct Case
{
   Ints perm, size, outerSizeA, outerSizeB;
   int numThreads;
   bool useRowMajor, conjA, betaIsZero;
};

template<typename floatType>
struct Element
{
   static const char* name() { return sizeof(floatType) == 4 ? "float" : "double"; }
   static floatType make(double re, double) { return re; }
   static floatType conj(floatType x) { return x; }
};
template<typename real>
struct Element<std::complex<real> >
{
   static const char* name() { return sizeof(real) == 4 ? "float complex" : "double complex"; }
   static std::complex<real> make(double re, double im) { return std::complex<real>(re, im); }
   static std::complex<real> conj(std::complex<real> x) { return std::conj(x); }
};

static size_t product(const Ints &v)
{
   return std::accumulate(v.begin(), v.end(), (size_t) 1, std::multiplies<size_t>());
}

static std::vector<size_t> strides(const Ints &outerSize, bool useRowMajor)
{
   const int dim = outerSize.size();
   std::vector<size_t> stride(dim);
   size_t total = 1;
   for(int k=0; k < dim; ++k){
      const int i = useRowMajor ? dim-1-k : k;
      stride[i] = total;
      total *= outerSize[i];
   }
   return stride;
}

// Whether two indices that HPTT keeps have stride 1 in the same tensor. It drops an index of
// size 1 that is padded in neither tensor.
static bool sharesStride1(const Case &c)
{
   const std::vector<size_t> strideA = strides(c.outerSizeA, c.useRowMajor);
   const std::vector<size_t> strideB = strides(c.outerSizeB, c.useRowMajor);
   int stride1A = 0, stride1B = 0;
   for(size_t i=0; i < c.perm.size(); ++i){
      const int idx = c.perm[i];
      if( c.size[idx] == 1 && c.outerSizeA[idx] == 1 && c.outerSizeB[i] == 1 )
         continue;
      stride1A += strideA[idx] == 1;
      stride1B += strideB[i] == 1;
   }
   return stride1A > 1 || stride1B > 1;
}

static void print(const char *label, const Ints &v)
{
   printf(" %s=", label);
   for(int x : v)
      printf("%d,", x);
}

// Returns whether B has the expected values after create_plan() and after execute(). A positive
// maxCandidates selects the create_plan() that takes a limit on the auto-tuning candidates and
// always uses MEASURE; then the plan also has to return that limit.
template<typename floatType>
static bool check(const Case &c, hptt::SelectionMethod method, int maxCandidates = -1)
{
   assert( maxCandidates <= 0 || method == hptt::MEASURE );
   typedef Element<floatType> E;
   const int dim = c.perm.size();
   const size_t margin = 4096;
   const double nan = std::numeric_limits<double>::quiet_NaN();

   std::vector<floatType> A(product(c.outerSizeA) + 2*margin, E::make(nan, nan));
   std::vector<floatType> B(product(c.outerSizeB) + 2*margin, E::make(-7, -7));
   const floatType alpha = E::make(2, 1);
   const floatType beta = c.betaIsZero ? E::make(0, 0) : E::make(3, 1);

   const std::vector<size_t> strideA = strides(c.outerSizeA, c.useRowMajor);
   const std::vector<size_t> strideB = strides(c.outerSizeB, c.useRowMajor);
   std::vector<size_t> written;
   std::vector<floatType> results;
   Ints idx(dim, 0);
   for(size_t n=0; n < product(c.size); ++n){
      size_t a = margin, b = margin;
      for(int i=0; i < dim; ++i){
         a += idx[i] * strideA[i];
         b += idx[c.perm[i]] * strideB[i];
      }
      A[a] = E::make(n % 1009 + 1, n % 97);
      B[b] = E::make(n % 89, 5);
      const floatType x = c.conjA ? E::conj(A[a]) : A[a];
      written.push_back(b);
      results.push_back(c.betaIsZero ? alpha * x : alpha * x + beta * B[b]);
      for(int i=0; i < dim && ++idx[i] == c.size[i]; ++i)
         idx[i] = 0;
   }
   const std::vector<floatType> initial(B);
   std::vector<floatType> expected(B);
   for(size_t n=0; n < written.size(); ++n)
      expected[written[n]] = results[n];

   auto plan = maxCandidates > 0 ?
      hptt::create_plan(c.perm.data(), dim,
         alpha, A.data() + margin, c.size.data(), c.outerSizeA.data(),
         beta, B.data() + margin, c.outerSizeB.data(),
         maxCandidates, c.numThreads, nullptr, c.useRowMajor) :
      hptt::create_plan(c.perm.data(), dim,
         alpha, A.data() + margin, c.size.data(), c.outerSizeA.data(),
         beta, B.data() + margin, c.outerSizeB.data(),
         method, c.numThreads, nullptr, c.useRowMajor);
   bool correct = true;
   if( c.betaIsZero && method != hptt::ESTIMATE )
      for(size_t b : written){
         // auto-tuning may set these elements to zero, but to nothing else
         correct = correct && (B[b] == initial[b] || B[b] == E::make(0, 0));
         B[b] = initial[b];
      }
   correct = correct && B == initial;
   if( maxCandidates > 0 )
      correct = correct && plan->getMaxAutotuningCandidates() == maxCandidates;

   plan->setConjA(c.conjA);
   plan->execute();
   correct = correct && B == expected;
   if( !correct ){
      printf("[ERROR] %s:", E::name());
      print("perm", c.perm);
      print("size", c.size);
      print("outerSizeA", c.outerSizeA);
      print("outerSizeB", c.outerSizeB);
      printf(" numThreads=%d useRowMajor=%d conjA=%d betaIsZero=%d selectionMethod=%d maxCandidates=%d\n",
            c.numThreads, c.useRowMajor, c.conjA, c.betaIsZero, method, maxCandidates);
   }
   return correct;
}

static Case randomCase(std::mt19937 &gen, int maxDim, bool padded)
{
   auto random = [&gen](int lo, int hi) { return (int) (lo + gen() % (hi - lo + 1)); };
   while( true ){
      Case c;
      const int dim = random(1, maxDim);
      for(int i=0; i < dim; ++i){
         const int kind = random(0, 5);
         c.size.push_back(kind < 2 ? 1 : kind < 5 ? random(2, 5) : random(6, 70));
         c.perm.push_back(i);
      }
      for(int i=dim-1; i > 0; --i)
         std::swap(c.perm[i], c.perm[random(0, i)]);
      for(int i=0; i < dim; ++i){
         c.outerSizeA.push_back(c.size[i] + (padded && random(0, 1) ? random(1, 3) : 0));
         c.outerSizeB.push_back(c.size[c.perm[i]] + (padded && random(0, 1) ? random(1, 3) : 0));
      }
      c.numThreads = random(0, 1) ? 1 : random(2, 6);
      c.useRowMajor = random(0, 1);
      c.conjA = random(0, 1);
      c.betaIsZero = random(0, 1);
      if( product(c.outerSizeA) <= 20000 && product(c.outerSizeB) <= 20000 )
         return c;
   }
}

static Case fixedCase(const Ints &perm, const Ints &size, const Ints &outerSizeA, const Ints &outerSizeB)
{
   Case c;
   c.perm = perm;
   c.size = size;
   c.outerSizeA = outerSizeA;
   c.outerSizeB = outerSizeB;
   c.numThreads = 1;
   c.useRowMajor = c.conjA = c.betaIsZero = false;
   return c;
}

// The order of the indices is reversed, and all but the first and the last have size 1. Each of
// those is padded in only one tensor, so HPTT keeps all of them. Half of them are padded in A and
// half in B, so both allocations have the same size.
static Case thirtyTwoIndices()
{
   const int dim = 32;
   Ints perm(dim), size(dim, 1), outerSizeA(dim, 1), outerSizeB(dim, 1);
   for(int i=0; i < dim; ++i)
      perm[i] = dim-1-i;
   size[0] = outerSizeA[0] = outerSizeB[dim-1] = 3;
   size[dim-1] = outerSizeA[dim-1] = outerSizeB[0] = 5;
   for(int i=1; i < dim-1; ++i)
      (i % 2 ? outerSizeA[i] : outerSizeB[dim-1-i]) = 2;
   return fixedCase(perm, size, outerSizeA, outerSizeB);
}

template<typename floatType>
static int runTests()
{
   int errors = 0;

   errors += !check<floatType>(fixedCase({0,2,1}, {2,2,2}, {2,2,2}, {3,2,2}), hptt::ESTIMATE);
   errors += !check<floatType>(fixedCase({3,2,1,0}, {1,7,9,1}, {1,9,9,2}, {1,10,9,2}), hptt::ESTIMATE);
   // Two indices have stride 1 in A, or in B. With 256-bit registers, HPTT splits the size 63 into
   // whole blocks, a half block, a quarter block and single elements for every type.
   errors += !check<floatType>(fixedCase({1,0,2}, {1,63,3}, {1,63,10}, {63,2,3}), hptt::ESTIMATE);
   errors += !check<floatType>(fixedCase({1,0,2}, {63,1,3}, {63,2,3}, {1,63,10}), hptt::ESTIMATE);
   errors += !check<floatType>(thirtyTwoIndices(), hptt::ESTIMATE);

   std::mt19937 gen(1);
   int largerB = 0, sharedStride1 = 0;
   for(int i=0; i < 2000; ++i){
      const Case c = randomCase(gen, 6, true);
      largerB += product(c.outerSizeB) > product(c.outerSizeA);
      sharedStride1 += sharesStride1(c);
      errors += !check<floatType>(c, hptt::ESTIMATE);
   }
   if( largerB == 0 || sharedStride1 == 0 ){
      printf("[ERROR] the random cases do not cover a larger B or a shared stride of 1.\n");
      ++errors;
   }

   for(int i=0; i < 40; ++i){
      const Case c = randomCase(gen, 4, i % 2);
      errors += !check<floatType>(c, hptt::MEASURE);
      // MEASURE creates at most 201 plans, so the second limit is above their number
      errors += !check<floatType>(c, hptt::MEASURE, 2);
      errors += !check<floatType>(c, hptt::MEASURE, 1000);
   }
   printf("%s tests: %d errors\n", Element<floatType>::name(), errors);
   return errors;
}

int main()
{
   int errors = 0;
   errors += runTests<float>();
   errors += runTests<double>();
   errors += runTests<hptt::FloatComplex>();
   errors += runTests<hptt::DoubleComplex>();
   if( errors > 0 )
      return 1;
   printf("[SUCCESS] All tests have passed.\n");
   return 0;
}
