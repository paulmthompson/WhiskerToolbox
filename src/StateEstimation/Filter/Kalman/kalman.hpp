/**
 * 
 * 
 * The MIT License (MIT)

Copyright (c) 2014 Hayk Martirosyan

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
* Kalman filter implementation using Eigen. Based on the following
* introductory paper:
*
*     http://www.cs.unc.edu/~welch/media/pdf/kalman_intro.pdf
*
* @author: Hayk Martirosyan
* @date: 2014.11.15
*/

#ifndef STATE_ESTIMATION_KALMAN_HPP
#define STATE_ESTIMATION_KALMAN_HPP

#include <Eigen/Dense>


class KalmanFilter {

public:
    /**
  * Create a Kalman filter with the specified matrices.
  *   A - System dynamics matrix
  *   C - Output matrix
  *   Q - Process noise covariance
  *   R - Measurement noise covariance
  *   P - Estimate error covariance
  */
    KalmanFilter(
            double dt,
            Eigen::MatrixXd const & A,
            Eigen::MatrixXd const & C,
            Eigen::MatrixXd const & Q,
            Eigen::MatrixXd const & R,
            Eigen::MatrixXd const & P);

    /**
  * Create a blank estimator.
  */
    KalmanFilter();

    /**
  * Initialize the filter with initial states as zero.
  */
    void init();

    /**
  * Initialize the filter with a guess for initial states.
  */
    void init(double t0_init, Eigen::VectorXd const & x0);

    /**
  * Update the estimated state based on measured values. The
  * time step is assumed to remain constant.
  */
    void update(Eigen::VectorXd const & y);

    /**
  * Update the estimated state based on measured values,
  * using the given time step and dynamics matrix.
  */
    void update(Eigen::VectorXd const & y, double dt_step, Eigen::MatrixXd const & A_mat);

    /**
  * Return the current state and time.
  */
    Eigen::VectorXd state() { return x_hat; }
    double time() { return t; }

private:
    // Matrices for computation
    Eigen::MatrixXd A, C, Q, R, P, K, P0;

    // System dimensions
    Eigen::Index m{0}, n{0};

    // Initial and current time
    double t0{0.0}, t{0.0};

    // Discrete time step
    double dt{0.0};

    // Is the filter initialized?
    bool initialized{false};

    // n-size identity
    Eigen::MatrixXd I;

    // Estimated states
    Eigen::VectorXd x_hat, x_hat_new;
};

#endif