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

#include "kalman.hpp"

#include <iostream>
#include <stdexcept>

KalmanFilter::KalmanFilter(
        double dt,
        Eigen::MatrixXd const & A,
        Eigen::MatrixXd const & C,
        Eigen::MatrixXd const & Q,
        Eigen::MatrixXd const & R,
        Eigen::MatrixXd const & P)
    : A(A),
      C(C),
      Q(Q),
      R(R),
      P0(P),
      m(C.rows()),
      n(A.rows()),
      dt(dt),
      initialized(false),
      I(n, n),
      x_hat(n),
      x_hat_new(n) {
    I.setIdentity();
}

KalmanFilter::KalmanFilter() {}

void KalmanFilter::init(double t0_init, Eigen::VectorXd const & x0) {
    x_hat = x0;
    P = P0;
    this->t0 = t0_init;
    t = t0_init;
    initialized = true;
}

void KalmanFilter::init() {
    x_hat.setZero();
    P = P0;
    t0 = 0;
    t = t0;
    initialized = true;
}

void KalmanFilter::update(Eigen::VectorXd const & y) {

    if (!initialized)
        throw std::runtime_error("Filter is not initialized!");

    x_hat_new = A * x_hat;
    P = A * P * A.transpose() + Q;
    K = P * C.transpose() * (C * P * C.transpose() + R).inverse();
    x_hat_new += K * (y - C * x_hat_new);
    P = (I - K * C) * P;
    x_hat = x_hat_new;

    t += dt;
}

void KalmanFilter::update(Eigen::VectorXd const & y, double dt_step, Eigen::MatrixXd const & A_mat) {

    this->A = A_mat;
    this->dt = dt_step;
    update(y);
}