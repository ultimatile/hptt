#pragma once

#include <cstddef>
#include <functional>
#include <numeric>
#include <vector>

typedef std::vector<int> Ints;

static inline size_t product(const Ints &v)
{
   return std::accumulate(v.begin(), v.end(), (size_t) 1, std::multiplies<size_t>());
}

static inline std::vector<size_t> strides(const Ints &outerSize, bool useRowMajor)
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
