#ifndef STATE_ESTIMATION_COMMON_HPP
#define STATE_ESTIMATION_COMMON_HPP

#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <Eigen/Dense>

#include <any>
#include <cstddef>
#include <map>
#include <vector>

namespace StateEstimation {

// --- Core Data Structures ---

/// @brief Represents the state (mean and covariance) of a tracked object.
struct FilterState {
    Eigen::VectorXd state_mean;
    Eigen::MatrixXd state_covariance;
};

/// @brief Represents a measurement (an extracted feature vector).
struct Measurement {
    Eigen::VectorXd feature_vector;
};

/// @brief Stores memoized feature calculations for a single data object.
using FeatureCache = std::map<std::string, std::any>;

/// @brief Represents a predicted state for a tracked group.
struct Prediction {
    GroupId group_id;
    FilterState filter_state;
};

/// @brief Represents an unassigned observation.
struct Observation {
    EntityId entity_id;
};

/// @brief The result of the assignment process.
struct Assignment {
    // Maps Observation index to Prediction index.
    std::map<std::size_t, std::size_t> observation_to_prediction;

    // Cost information for each assignment (for identity confidence tracking)
    std::map<std::size_t, double> assignment_costs;

    // Maximum cost threshold used for this assignment
    double cost_threshold = 1.0;
};

/**
 * @brief Smoothed results for each group over frames.
 */
using SmoothedResults = std::map<GroupId, std::vector<FilterState>>;

/**
 * @brief Progress callback as percent complete [0,100].
 */
using ProgressCallback = std::function<void(int)>;


}// namespace StateEstimation

#endif// STATE_ESTIMATION_COMMON_HPP
