/* This is an implementation of the Hungarian algorithm in C++
 * The Hungarian algorithm, also know as Munkres or Kuhn-Munkres
 * algorithm is usefull for solving the assignment problem.
 *
 * Assignment problem: Let C be an n x n matrix 
 * representing the costs of each of n workers to perform any of n jobs.
 * The assignment problem is to assign jobs to workers so as to 
 * minimize the total cost. Since each worker can perform only one job and 
 * each job can be assigned to only one worker the assignments constitute 
 * an independent set of the matrix C.
 * 
 * It is a port heavily based on http://csclab.murraystate.edu/~bob.pilgrim/445/munkres.html
 * 
 * This version is written by Fernando B. Giannasi */
// Local modifications (WhiskerToolbox):
// - Zero-initialized path_row_0 / path_col_0 in hungarian() and hungarian_with_assignment()
//   to satisfy clangsa core.CallAndMessage.
// - Converted internal step4/step5 row/col indices and augmenting path to std::size_t /
//   std::optional / std::array<std::size_t, 2> to eliminate -Wsign-conversion warnings.

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <list>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>


namespace Munkres {

/* Utility function to print Matrix */
template<template<typename, typename...> class Container,
         typename T,
         typename... Args>
//disable for string, which is std::basic_string<char>, a container itself
typename std::enable_if<!std::is_convertible<Container<T, Args...>, std::string>::value &&
                                !std::is_constructible<Container<T, Args...>, std::string>::value,
                        std::ostream &>::type
operator<<(std::ostream & os, Container<T, Args...> const & con) {
    os << " ";
    for (auto & elem: con)
        os << elem << " ";

    os << "\n";
    return os;
}

/* Handle negative elements if present. If allowed = true, add abs(minval) to 
  * every element to create one zero. Else throw an exception */
template<typename T>
void handle_negatives(std::vector<std::vector<T>> & matrix,
                      bool allowed = true) {
    T minval = std::numeric_limits<T>::max();

    for (auto & elem: matrix)
        for (auto & num: elem)
            minval = std::min(minval, num);

    if (minval < 0) {
        if (!allowed) {//throw
            throw std::runtime_error("Only non-negative values allowed");
        } else {// add abs(minval) to every element to create one zero
            minval = abs(minval);

            for (auto & elem: matrix)
                for (auto & num: elem)
                    num += minval;
        }
    }
}

/* Ensure that the matrix is square by the addition of dummy rows/columns if necessary */
template<typename T>
void pad_matrix(std::vector<std::vector<T>> & matrix) {
    std::size_t i_size = matrix.size();
    std::size_t j_size = matrix[0].size();

    if (i_size > j_size) {
        for (auto & vec: matrix)
            vec.resize(i_size, std::numeric_limits<T>::max());
    } else if (i_size < j_size) {
        while (matrix.size() < j_size)
            matrix.push_back(std::vector<T>(j_size, std::numeric_limits<T>::max()));
    }
}

/* For each row of the matrix, find the smallest element and subtract it from every 
  * element in its row.  
  * For each col of the matrix, find the smallest element and subtract it from every 
  * element in its col. Go to Step 2. */
template<typename T>
void step1(std::vector<std::vector<T>> & matrix,
           int & step) {
    // process rows
    for (auto & row: matrix) {
        auto smallest = *std::min_element(begin(row), end(row));
        if (smallest > 0)
            for (auto & n: row)
                n -= smallest;
    }

    // process cols
    std::size_t const sz = matrix.size();// square matrix is granted
    for (std::size_t j = 0; j < sz; ++j) {
        T minval = std::numeric_limits<T>::max();
        for (std::size_t i = 0; i < sz; ++i) {
            minval = std::min(minval, matrix[i][j]);
        }

        if (minval > 0) {
            for (std::size_t i = 0; i < sz; ++i) {
                matrix[i][j] -= minval;
            }
        }
    }

    step = 2;
}

/* helper to clear the temporary vectors */
inline void clear_covers(std::vector<int> & cover) {
    for (auto & n: cover) n = 0;
}

/* Find a zero (Z) in the resulting matrix.  If there is no starred zero in its row or 
  * column, star Z. Repeat for each element in the matrix. Go to Step 3.  In this step, 
  * we introduce the mask matrix M, which in the same dimensions as the cost matrix and 
  * is used to star and prime zeros of the cost matrix.  If M(i,j)=1 then C(i,j) is a 
  * starred zero,  If M(i,j)=2 then C(i,j) is a primed zero.  We also define two vectors 
  * RowCover and ColCover that are used to "cover" the rows and columns of the cost matrix.
  * In the nested loop (over indices i and j) we check to see if C(i,j) is a zero value 
  * and if its column or row is not already covered.  If not then we star this zero 
  * (i.e. set M(i,j)=1) and cover its row and column (i.e. set R_cov(i)=1 and C_cov(j)=1).
  * Before we go on to Step 3, we uncover all rows and columns so that we can use the 
  * cover vectors to help us count the number of starred zeros. */
template<typename T>
void step2(std::vector<std::vector<T>> const & matrix,
           std::vector<std::vector<int>> & M,
           std::vector<int> & RowCover,
           std::vector<int> & ColCover,
           int & step) {
    std::size_t const sz = matrix.size();

    for (std::size_t r = 0; r < sz; ++r)
        for (std::size_t c = 0; c < sz; ++c)
            if (matrix[r][c] == 0)
                if (RowCover[r] == 0 && ColCover[c] == 0) {
                    M[r][c] = 1;
                    RowCover[r] = 1;
                    ColCover[c] = 1;
                }

    clear_covers(RowCover);// reset vectors for posterior using
    clear_covers(ColCover);

    step = 3;
}


/* Cover each column containing a starred zero.  If K columns are covered, the starred 
  * zeros describe a complete set of unique assignments.  In this case, Go to DONE, 
  * otherwise, Go to Step 4. Once we have searched the entire cost matrix, we count the 
  * number of independent zeros found.  If we have found (and starred) K independent zeros 
  * then we are done.  If not we procede to Step 4.*/
void step3(std::vector<std::vector<int>> const & M,
           std::vector<int> & ColCover,
           int & step) {
    std::size_t const sz = M.size();
    std::size_t colcount = 0;

    for (std::size_t r = 0; r < sz; ++r)
        for (std::size_t c = 0; c < sz; ++c)
            if (M[r][c] == 1)
                ColCover[c] = 1;

    for (auto & n: ColCover)
        if (n == 1)
            colcount++;

    if (colcount >= sz) {
        step = 7;// solution found
    } else {
        step = 4;
    }
}

// Following functions to support step 4
template<typename T>
std::optional<std::pair<std::size_t, std::size_t>> find_a_zero(
        std::vector<std::vector<T>> const & matrix,
        std::vector<int> const & RowCover,
        std::vector<int> const & ColCover) {
    std::size_t const sz = matrix.size();
    for (std::size_t r = 0; r < sz; ++r) {
        for (std::size_t c = 0; c < sz; ++c) {
            if (matrix[r][c] == 0 && RowCover[r] == 0 && ColCover[c] == 0) {
                return std::pair<std::size_t, std::size_t>{r, c};
            }
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> find_star_in_row(std::size_t row,
                                            std::vector<std::vector<int>> const & M) {
    std::optional<std::size_t> col;
    for (std::size_t c = 0; c < M.size(); ++c) {
        if (M[row][c] == 1) {
            col = c;
        }
    }
    return col;
}


/* Find a noncovered zero and prime it.  If there is no starred zero in the row containing
  * this primed zero, Go to Step 5.  Otherwise, cover this row and uncover the column 
  * containing the starred zero. Continue in this manner until there are no uncovered zeros
  * left. Save the smallest uncovered value and Go to Step 6. */
template<typename T>
void step4(std::vector<std::vector<T>> const & matrix,
           std::vector<std::vector<int>> & M,
           std::vector<int> & RowCover,
           std::vector<int> & ColCover,
           std::size_t & path_row_0,
           std::size_t & path_col_0,
           int & step) {
    bool done = false;

    while (!done) {
        auto const zero = find_a_zero(matrix, RowCover, ColCover);

        if (!zero) {
            done = true;
            step = 6;
        } else {
            auto const [row, col] = *zero;
            M[row][col] = 2;
            if (auto const star_col = find_star_in_row(row, M)) {
                RowCover[row] = 1;
                ColCover[*star_col] = 0;
            } else {
                done = true;
                step = 5;
                path_row_0 = row;
                path_col_0 = col;
            }
        }
    }
}

// Following functions to support step 5
std::optional<std::size_t> find_star_in_col(std::size_t c,
                                            std::vector<std::vector<int>> const & M) {
    std::optional<std::size_t> r;
    for (std::size_t i = 0; i < M.size(); ++i) {
        if (M[i][c] == 1) {
            r = i;
        }
    }
    return r;
}

std::optional<std::size_t> find_prime_in_row(std::size_t r,
                                             std::vector<std::vector<int>> const & M) {
    std::optional<std::size_t> c;
    for (std::size_t j = 0; j < M.size(); ++j) {
        if (M[r][j] == 2) {
            c = j;
        }
    }
    return c;
}

void augment_path(std::vector<std::array<std::size_t, 2>> const & path,
                  std::size_t path_count,
                  std::vector<std::vector<int>> & M) {
    for (std::size_t p = 0; p < path_count; ++p) {
        if (M[path[p][0]][path[p][1]] == 1) {
            M[path[p][0]][path[p][1]] = 0;
        } else {
            M[path[p][0]][path[p][1]] = 1;
        }
    }
}

void erase_primes(std::vector<std::vector<int>> & M) {
    for (auto & row: M)
        for (auto & val: row)
            if (val == 2)
                val = 0;
}


/* Construct a series of alternating primed and starred zeros as follows.  
  * Let Z0 represent the uncovered primed zero found in Step 4.  Let Z1 denote the 
  * starred zero in the column of Z0 (if any). Let Z2 denote the primed zero in the 
  * row of Z1 (there will always be one).  Continue until the series terminates at a 
  * primed zero that has no starred zero in its column.  Unstar each starred zero of 
  * the series, star each primed zero of the series, erase all primes and uncover every 
  * line in the matrix.  Return to Step 3.  You may notice that Step 5 seems vaguely 
  * familiar.  It is a verbal description of the augmenting path algorithm (for solving
  * the maximal matching problem). */
void step5(std::vector<std::array<std::size_t, 2>> & path,
           std::size_t path_row_0,
           std::size_t path_col_0,
           std::vector<std::vector<int>> & M,
           std::vector<int> & RowCover,
           std::vector<int> & ColCover,
           int & step) {
    std::size_t path_count = 1;

    path[path_count - 1][0] = path_row_0;
    path[path_count - 1][1] = path_col_0;

    bool done = false;
    while (!done) {
        if (auto const r = find_star_in_col(path[path_count - 1][1], M)) {
            path_count += 1;
            // Bounds check to prevent buffer overflow
            if (path_count > path.size()) {
                throw std::runtime_error("Hungarian algorithm: path length exceeded maximum size");
            }
            path[path_count - 1][0] = *r;
            path[path_count - 1][1] = path[path_count - 2][1];
        } else {
            done = true;
        }

        if (!done) {
            auto const c = find_prime_in_row(path[path_count - 1][0], M);
            if (!c) {
                throw std::runtime_error("Hungarian algorithm: expected primed zero in row");
            }
            path_count += 1;
            // Bounds check to prevent buffer overflow
            if (path_count > path.size()) {
                throw std::runtime_error("Hungarian algorithm: path length exceeded maximum size");
            }
            path[path_count - 1][0] = path[path_count - 2][0];
            path[path_count - 1][1] = *c;
        }
    }

    augment_path(path, path_count, M);
    clear_covers(RowCover);
    clear_covers(ColCover);
    erase_primes(M);

    step = 3;
}

// methods to support step 6
template<typename T>
void find_smallest(T & minval,
                   std::vector<std::vector<T>> const & matrix,
                   std::vector<int> const & RowCover,
                   std::vector<int> const & ColCover) {
    for (unsigned r = 0; r < matrix.size(); r++)
        for (unsigned c = 0; c < matrix.size(); c++)
            if (RowCover[r] == 0 && ColCover[c] == 0)
                if (minval > matrix[r][c])
                    minval = matrix[r][c];
}

/* Add the value found in Step 4 to every element of each covered row, and subtract it 
  * from every element of each uncovered column.  Return to Step 4 without altering any
  * stars, primes, or covered lines. Notice that this step uses the smallest uncovered 
  * value in the cost matrix to modify the matrix.  Even though this step refers to the
  * value being found in Step 4 it is more convenient to wait until you reach Step 6 
  * before searching for this value.  It may seem that since the values in the cost 
  * matrix are being altered, we would lose sight of the original problem.  
  * However, we are only changing certain values that have already been tested and 
  * found not to be elements of the minimal assignment.  Also we are only changing the 
  * values by an amount equal to the smallest value in the cost matrix, so we will not
  * jump over the optimal (i.e. minimal assignment) with this change. */
template<typename T>
void step6(std::vector<std::vector<T>> & matrix,
           std::vector<int> const & RowCover,
           std::vector<int> const & ColCover,
           int & step) {
    T minval = std::numeric_limits<T>::max();
    find_smallest(minval, matrix, RowCover, ColCover);

    std::size_t const sz = matrix.size();
    for (std::size_t r = 0; r < sz; r++)
        for (std::size_t c = 0; c < sz; c++) {
            if (RowCover[r] == 1)
                matrix[r][c] += minval;
            if (ColCover[c] == 0)
                matrix[r][c] -= minval;
        }

    step = 4;
}

/* Calculates the optimal cost from mask matrix */
template<template<typename, typename...> class Container,
         typename T,
         typename... Args>
T output_solution(Container<Container<T, Args...>> const & original,
                  std::vector<std::vector<int>> const & M) {
    T res = 0;

    for (unsigned j = 0; j < original.begin()->size(); ++j)
        for (unsigned i = 0; i < original.size(); ++i)
            if (M[i][j]) {
                auto it1 = original.begin();
                std::advance(it1, i);
                auto it2 = it1->begin();
                std::advance(it2, j);
                res += *it2;
                continue;
            }

    return res;
}


/* Main function of the algorithm */
template<template<typename, typename...> class Container,
         typename T,
         typename... Args>
typename std::enable_if<std::is_integral<T>::value, T>::type// Work only on integral types
hungarian(Container<Container<T, Args...>> const & original,
          bool allow_negatives = true) {
    /* Initialize data structures */

    // Work on a vector copy to preserve original matrix
    // Didn't passed by value cause needed to access both
    std::vector<std::vector<T>> matrix(original.size(),
                                       std::vector<T>(original.begin()->size()));

    auto it = original.begin();
    for (auto & vec: matrix) {
        std::copy(it->begin(), it->end(), vec.begin());
        it = std::next(it);
    }

    // handle negative values -> pass true if allowed or false otherwise
    // if it is an unsigned type just skip this step
    if (!std::is_unsigned<T>::value) {
        handle_negatives(matrix, allow_negatives);
    }


    // make square matrix
    pad_matrix(matrix);
    std::size_t sz = matrix.size();

    /* The masked matrix M.  If M(i,j)=1 then C(i,j) is a starred zero,  
      * If M(i,j)=2 then C(i,j) is a primed zero. */
    std::vector<std::vector<int>> M(sz, std::vector<int>(sz, 0));

    /* We also define two vectors RowCover and ColCover that are used to "cover" 
      *the rows and columns of the cost matrix C*/
    std::vector<int> RowCover(sz, 0);
    std::vector<int> ColCover(sz, 0);

    std::size_t path_row_0 = 0;
    std::size_t path_col_0 = 0;//temporary to hold the smallest uncovered value

    // Array for the augmenting path algorithm
    // Path can potentially alternate between starred and primed zeros up to 2*sz length
    std::vector<std::array<std::size_t, 2>> path(2 * sz, {0, 0});

    /* Now Work The Steps */
    bool done = false;
    int step = 1;
    while (!done) {
        switch (step) {
            case 1:
                step1(matrix, step);
                break;
            case 2:
                step2(matrix, M, RowCover, ColCover, step);
                break;
            case 3:
                step3(M, ColCover, step);
                break;
            case 4:
                step4(matrix, M, RowCover, ColCover, path_row_0, path_col_0, step);
                break;
            case 5:
                step5(path, path_row_0, path_col_0, M, RowCover, ColCover, step);
                break;
            case 6:
                step6(matrix, RowCover, ColCover, step);
                break;
            case 7:
                for (auto & vec: M) { vec.resize(original.begin()->size()); }
                M.resize(original.size());
                done = true;
                break;
            default:
                done = true;
                break;
        }
    }

    //Printing part (optional)
    //std::cout << "Cost Matrix: \n" << original << std::endl
    //          << "Optimal assignment: \n" << M;

    return output_solution<Container, T, Args...>(original, M);
}

template<template<typename, typename...> class Container,
         typename T,
         typename... Args>
typename std::enable_if<std::is_integral<T>::value, T>::type
hungarian_with_assignment(Container<Container<T, Args...>> const & original,
                          std::vector<std::vector<int>> & assignment_matrix,
                          bool allow_negatives) {
    Container<Container<T, Args...>> matrix(original);

    // handle negative values -> pass true if allowed or false otherwise
    // if it is an unsigned type just skip this step
    if constexpr (!std::is_unsigned_v<T>) {
        handle_negatives(matrix, allow_negatives);
    }

    /* If the problem is an odd sized matrix then we adjust to an even size by padding with zeroes  */
    pad_matrix(matrix);
    std::size_t sz = matrix.size();

    /* The masked matrix M.  If M(i,j)=1 then C(i,j) is a starred zero,  
      * If M(i,j)=2 then C(i,j) is a primed zero. */
    std::vector<std::vector<int>> M(sz, std::vector<int>(sz, 0));

    /* We also define two vectors RowCover and ColCover that are used to "cover" 
      *the rows and columns of the cost matrix C*/
    std::vector<int> RowCover(sz, 0);
    std::vector<int> ColCover(sz, 0);

    std::size_t path_row_0 = 0;
    std::size_t path_col_0 = 0;//temporary to hold the smallest uncovered value

    // Array for the augmenting path algorithm
    // Path can potentially alternate between starred and primed zeros up to 2*sz length
    std::vector<std::array<std::size_t, 2>> path(2 * sz, {0, 0});

    /* Now Work The Steps */
    bool done = false;
    int step = 1;
    while (!done) {
        switch (step) {
            case 1:
                step1(matrix, step);
                break;
            case 2:
                step2(matrix, M, RowCover, ColCover, step);
                break;
            case 3:
                step3(M, ColCover, step);
                break;
            case 4:
                step4(matrix, M, RowCover, ColCover, path_row_0, path_col_0, step);
                break;
            case 5:
                step5(path, path_row_0, path_col_0, M, RowCover, ColCover, step);
                break;
            case 6:
                step6(matrix, RowCover, ColCover, step);
                break;
            case 7:
                for (auto & vec: M) { vec.resize(original.begin()->size()); }
                M.resize(original.size());
                done = true;
                break;
            default:
                done = true;
                break;
        }
    }

    // Copy the assignment matrix to output
    assignment_matrix = M;

    return output_solution<Container, T, Args...>(original, M);
}


}// namespace Munkres

// Explicit instantiation for the types we need
template int Munkres::hungarian<std::vector, int>(
        std::vector<std::vector<int>> const & original, bool allow_negatives);

template int Munkres::hungarian_with_assignment<std::vector, int>(
        std::vector<std::vector<int>> const & original,
        std::vector<std::vector<int>> & assignment_matrix,
        bool allow_negatives);
/*
 int main() //example of usage
 {
     using namespace Munkres;
     using namespace std;
     
     // work on multiple containers of the STL
     list<list<int>> matrix {{85,  12,  36,  83,  50,  96,  12,  1 },
                             {84,  35,  16,  17,  40,  94,  16,  52},
                             {14,  16,  8 ,  53,  14,  12,  70,  50},
                             {73,  83,  19,  44,  83,  66,  71,  18},
                             {36,  45,  29,  4 ,  61,  15,  70,  47},
                             {7 ,  14,  11,  69,  57,  32,  37,  81},
                             {9 ,  65,  38,  74,  87,  51,  86,  52},
                             {52,  40,  56,  10,  42,  2 ,  26,  36},
                             {85,  86,  36,  90,  49,  89,  41,  74},
                             {40,  67,  2 ,  70,  18,  5 ,  94,  43},
                             {85,  12,  36,  83,  50,  96,  12,  1 },
                             {84,  35,  16,  17,  40,  94,  16,  52},
                             {14,  16,  8 ,  53,  14,  12,  70,  50},
                             {73,  83,  19,  44,  83,  66,  71,  18},
                             {36,  45,  29,  4 ,  61,  15,  70,  47},
                             {7 ,  14,  11,  69,  57,  32,  37,  81},
                             {9 ,  65,  38,  74,  87,  51,  86,  52},
                             {52,  40,  56,  10,  42,  2 ,  26,  36},
                             {85,  86,  36,  90,  49,  89,  41,  74},
                             {40,  67,  2 ,  70,  18,  5 ,  94,  43}};
                                      
     auto res = hungarian(matrix);
     std::cout << "Optimal cost: " << res << std::endl;
     std::cout << "----------------- \n\n";
     
     vector<vector<vector<int>>> tests;
     
     tests.push_back({{25,40,35},
                      {40,60,35},
                      {20,40,25}});
     
     tests.push_back({{64,18,75},
                      {97,60,24},
                      {87,63,15}});
     
     tests.push_back({{80,40,50,46}, 
                      {40,70,20,25},
                      {30,10,20,30},
                      {35,20,25,30}});
     
     tests.push_back({{10,19,8,15},
                      {10,18,7,17},
                      {13,16,9,14},
                      {12,19,8,18},
                      {14,17,10,19}});
     
     for (auto& m: tests) {
         auto r = hungarian(m);
         std::cout << "Optimal cost: " << r << std::endl;
         std::cout << "----------------- \n\n";
     }
     
     return 0;
 }
     */