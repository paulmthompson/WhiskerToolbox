/**
 * @file HiddenMarkovModel.test.cpp
 * @brief Catch2 tests for MLCore::HiddenMarkovModelOperation
 *
 * Tests the Gaussian HMM implementation against synthetic temporal data
 * with known state transitions. Covers:
 * - Metadata (name, task type, default parameters)
 * - Sequence-based training and Viterbi decoding
 * - Frame-based fallback (train/predict)
 * - Forward-Backward probability estimation
 * - Transition matrix inspection
 * - Log-likelihood computation
 * - Feature dimension validation
 * - Edge cases (empty data, untrained model)
 * - Save/load round-trip
 * - Multi-dimensional emissions
 * - Registry integration
 */

#include "models/MLModelParameters.hpp"
#include "models/MLModelRegistry.hpp"
#include "models/MLTaskType.hpp"
#include "models/supervised/HiddenMarkovModelOperation.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <armadillo>

#include <optional>
#include <sstream>

using namespace MLCore;

// ============================================================================
// Helper: create synthetic 2-state HMM data
// ============================================================================

namespace {

/**
 * @brief Generate a 2-state temporal sequence with distinct Gaussian emissions
 *
 * State 0: emission centered around -2.0 (1D)
 * State 1: emission centered around +2.0 (1D)
 *
 * The state sequence alternates in blocks to create clear temporal structure:
 * [0,0,...,0, 1,1,...,1, 0,0,...,0, 1,1,...,1]
 *
 * @param block_size Number of frames per state block
 * @param num_blocks Number of state-0/state-1 pairs
 * @param seed       Random seed for reproducibility
 */
struct SyntheticSequenceData {
    arma::mat features;
    arma::Row<std::size_t> labels;
};

SyntheticSequenceData makeBlockSequence(
        std::size_t block_size = 50,
        std::size_t num_blocks = 4,
        arma::arma_rng::seed_type seed = 42) {
    arma::arma_rng::set_seed(seed);

    std::size_t const total = block_size * num_blocks * 2;
    SyntheticSequenceData data;
    data.features.set_size(1, total);
    data.labels.set_size(total);

    std::size_t col = 0;
    for (std::size_t b = 0; b < num_blocks; ++b) {
        // State 0 block
        for (std::size_t i = 0; i < block_size; ++i) {
            data.features(0, col) = -2.0 + arma::randn() * 0.3;
            data.labels(col) = 0;
            ++col;
        }
        // State 1 block
        for (std::size_t i = 0; i < block_size; ++i) {
            data.features(0, col) = +2.0 + arma::randn() * 0.3;
            data.labels(col) = 1;
            ++col;
        }
    }

    return data;
}

/**
 * @brief Generate multi-dimensional 2-state sequence data
 *
 * State 0: emissions centered around (-2, -1) in 2D
 * State 1: emissions centered around (+2, +1) in 2D
 */
SyntheticSequenceData makeMultiDimBlockSequence(
        std::size_t block_size = 40,
        std::size_t num_blocks = 3,
        arma::arma_rng::seed_type seed = 42) {
    arma::arma_rng::set_seed(seed);

    std::size_t const total = block_size * num_blocks * 2;
    SyntheticSequenceData data;
    data.features.set_size(2, total);
    data.labels.set_size(total);

    std::size_t col = 0;
    for (std::size_t b = 0; b < num_blocks; ++b) {
        for (std::size_t i = 0; i < block_size; ++i) {
            data.features(0, col) = -2.0 + arma::randn() * 0.3;
            data.features(1, col) = -1.0 + arma::randn() * 0.3;
            data.labels(col) = 0;
            ++col;
        }
        for (std::size_t i = 0; i < block_size; ++i) {
            data.features(0, col) = +2.0 + arma::randn() * 0.3;
            data.features(1, col) = +1.0 + arma::randn() * 0.3;
            data.labels(col) = 1;
            ++col;
        }
    }

    return data;
}

}// anonymous namespace

// ============================================================================
// Metadata tests
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - metadata", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;

    SECTION("name is 'Hidden Markov Model (Gaussian)'") {
        CHECK(hmm.getName() == "Hidden Markov Model (Gaussian)");
    }

    SECTION("task type is BinaryClassification") {
        CHECK(hmm.getTaskType() == MLTaskType::BinaryClassification);
    }

    SECTION("default parameters are HMMParameters") {
        auto params = hmm.getDefaultParameters();
        REQUIRE(params != nullptr);

        auto const * hmm_params = dynamic_cast<HMMParameters const *>(params.get());
        REQUIRE(hmm_params != nullptr);

        CHECK(hmm_params->num_states == 2);
        CHECK_THAT(hmm_params->tolerance,
                   Catch::Matchers::WithinAbs(1e-5, 1e-10));
    }

    SECTION("not trained initially") {
        CHECK_FALSE(hmm.isTrained());
        CHECK(hmm.numClasses() == 0);
        CHECK(hmm.numFeatures() == 0);
    }

    SECTION("isSequenceModel returns true") {
        CHECK(hmm.isSequenceModel());
    }
}

// ============================================================================
// Sequence-based training tests
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - trainSequences", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    SECTION("train with single sequence and default parameters") {
        std::vector<arma::mat> seqs{data.features};
        std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

        bool ok = hmm.trainSequences(seqs, labelSeqs, nullptr);
        CHECK(ok);
        CHECK(hmm.isTrained());
        CHECK(hmm.numClasses() == 2);
        CHECK(hmm.numFeatures() == 1);
    }

    SECTION("train with multiple sequences") {
        // Split into two separate sequences
        std::size_t const half = data.features.n_cols / 2;
        arma::mat seq1 = data.features.cols(0, half - 1);
        arma::mat seq2 = data.features.cols(half, data.features.n_cols - 1);
        arma::Row<std::size_t> lab1 = data.labels.subvec(0, half - 1);
        arma::Row<std::size_t> lab2 = data.labels.subvec(half, data.labels.n_elem - 1);

        std::vector<arma::mat> seqs{seq1, seq2};
        std::vector<arma::Row<std::size_t>> labelSeqs{lab1, lab2};

        bool ok = hmm.trainSequences(seqs, labelSeqs, nullptr);
        CHECK(ok);
        CHECK(hmm.isTrained());
    }

    SECTION("train with explicit parameters") {
        HMMParameters params;
        params.num_states = 2;
        params.tolerance = 1e-4;

        std::vector<arma::mat> seqs{data.features};
        std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

        bool ok = hmm.trainSequences(seqs, labelSeqs, &params);
        CHECK(ok);
        CHECK(hmm.isTrained());
    }
}

// ============================================================================
// Sequence training error handling
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - trainSequences error handling", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;

    SECTION("empty sequence vector") {
        std::vector<arma::mat> empty_seqs;
        std::vector<arma::Row<std::size_t>> empty_labels;
        CHECK_FALSE(hmm.trainSequences(empty_seqs, empty_labels, nullptr));
        CHECK_FALSE(hmm.isTrained());
    }

    SECTION("feature/label sequence count mismatch") {
        arma::mat feat(1, 10, arma::fill::randn);
        std::vector<arma::mat> seqs{feat};
        std::vector<arma::Row<std::size_t>> labels;// empty - count mismatch
        CHECK_FALSE(hmm.trainSequences(seqs, labels, nullptr));
    }

    SECTION("column/label count mismatch within a sequence") {
        arma::mat feat(1, 10, arma::fill::randn);
        arma::Row<std::size_t> lab(5, arma::fill::zeros);// mismatch
        std::vector<arma::mat> seqs{feat};
        std::vector<arma::Row<std::size_t>> labels{lab};
        CHECK_FALSE(hmm.trainSequences(seqs, labels, nullptr));
    }

    SECTION("inconsistent feature dimensions across sequences") {
        arma::mat feat1(1, 10, arma::fill::randn);
        arma::mat feat2(2, 10, arma::fill::randn);// different dim
        arma::Row<std::size_t> lab(10, arma::fill::zeros);
        std::vector<arma::mat> seqs{feat1, feat2};
        std::vector<arma::Row<std::size_t>> labels{lab, lab};
        CHECK_FALSE(hmm.trainSequences(seqs, labels, nullptr));
    }
}

// ============================================================================
// Frame-based fallback training
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - frame-based train/predict", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    SECTION("train() wraps input as single sequence") {
        bool ok = hmm.train(data.features, data.labels, nullptr);
        CHECK(ok);
        CHECK(hmm.isTrained());
        CHECK(hmm.numClasses() == 2);
        CHECK(hmm.numFeatures() == 1);
    }

    SECTION("predict() on trained model produces correct labels") {
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::Row<std::size_t> predictions;
        bool ok = hmm.predict(data.features, predictions);
        REQUIRE(ok);
        REQUIRE(predictions.n_elem == data.labels.n_elem);

        // Count correct predictions — HMM should recover most states
        // on well-separated data
        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }
}

// ============================================================================
// Sequence-based prediction (Viterbi)
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - predictSequences Viterbi decoding",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    // Train on the full sequence
    std::vector<arma::mat> trainSeqs{data.features};
    std::vector<arma::Row<std::size_t>> trainLabels{data.labels};
    REQUIRE(hmm.trainSequences(trainSeqs, trainLabels, nullptr));

    SECTION("predict recovers block states with high accuracy") {
        std::vector<arma::Row<std::size_t>> predSeqs;
        bool ok = hmm.predictSequences(trainSeqs, predSeqs);
        REQUIRE(ok);
        REQUIRE(predSeqs.size() == 1);
        REQUIRE(predSeqs[0].n_elem == data.labels.n_elem);

        std::size_t correct = arma::accu(predSeqs[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("predict on multiple sequences") {
        std::size_t const half = data.features.n_cols / 2;
        arma::mat seq1 = data.features.cols(0, half - 1);
        arma::mat seq2 = data.features.cols(half, data.features.n_cols - 1);

        std::vector<arma::mat> testSeqs{seq1, seq2};
        std::vector<arma::Row<std::size_t>> predSeqs;
        bool ok = hmm.predictSequences(testSeqs, predSeqs);
        REQUIRE(ok);
        REQUIRE(predSeqs.size() == 2);
        CHECK(predSeqs[0].n_elem == half);
        CHECK(predSeqs[1].n_elem == data.features.n_cols - half);
    }
}

// ============================================================================
// Prediction error handling
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - predict error handling", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;

    SECTION("predict on untrained model fails") {
        arma::mat features(1, 10, arma::fill::randn);
        arma::Row<std::size_t> predictions;
        CHECK_FALSE(hmm.predict(features, predictions));
    }

    SECTION("predictSequences on untrained model fails") {
        arma::mat features(1, 10, arma::fill::randn);
        std::vector<arma::mat> seqs{features};
        std::vector<arma::Row<std::size_t>> predSeqs;
        CHECK_FALSE(hmm.predictSequences(seqs, predSeqs));
    }

    SECTION("predict with empty features fails") {
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::mat empty_features;
        arma::Row<std::size_t> predictions;
        CHECK_FALSE(hmm.predict(empty_features, predictions));
    }

    SECTION("predict with dimension mismatch fails") {
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::mat wrong_dim(3, 10, arma::fill::randn);
        arma::Row<std::size_t> predictions;
        CHECK_FALSE(hmm.predict(wrong_dim, predictions));
    }

    SECTION("predictSequences with dimension mismatch fails") {
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::mat wrong_dim(3, 10, arma::fill::randn);
        std::vector<arma::mat> seqs{wrong_dim};
        std::vector<arma::Row<std::size_t>> predSeqs;
        CHECK_FALSE(hmm.predictSequences(seqs, predSeqs));
    }
}

// ============================================================================
// Forward-Backward probability estimation
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - predictProbabilities (Forward-Backward)",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);
    hmm.train(data.features, data.labels, nullptr);
    REQUIRE(hmm.isTrained());

    SECTION("returns matrix of correct dimensions") {
        arma::mat probs;
        bool ok = hmm.predictProbabilities(data.features, probs);
        REQUIRE(ok);
        CHECK(probs.n_rows == 2);// num_states
        CHECK(probs.n_cols == data.features.n_cols);
    }

    SECTION("probabilities sum to approximately 1 per column") {
        arma::mat probs;
        hmm.predictProbabilities(data.features, probs);

        arma::rowvec col_sums = arma::sum(probs, 0);
        for (std::size_t c = 0; c < col_sums.n_elem; ++c) {
            CHECK_THAT(col_sums(c), Catch::Matchers::WithinAbs(1.0, 0.01));
        }
    }

    SECTION("high state-0 probability in state-0 regions") {
        arma::mat probs;
        hmm.predictProbabilities(data.features, probs);

        // First block (indices 0–49) should be state 0
        double avg_state0_prob = arma::mean(probs.row(0).subvec(10, 40));
        CHECK(avg_state0_prob > 0.8);
    }

    SECTION("fails on untrained model") {
        HiddenMarkovModelOperation untrained;
        arma::mat probs;
        CHECK_FALSE(untrained.predictProbabilities(data.features, probs));
    }

    SECTION("fails on empty features") {
        arma::mat empty_features;
        arma::mat probs;
        CHECK_FALSE(hmm.predictProbabilities(empty_features, probs));
    }

    SECTION("fails on dimension mismatch") {
        arma::mat wrong_dim(3, 10, arma::fill::randn);
        arma::mat probs;
        CHECK_FALSE(hmm.predictProbabilities(wrong_dim, probs));
    }
}

// ============================================================================
// Transition matrix inspection
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - transition matrix", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);
    hmm.train(data.features, data.labels, nullptr);
    REQUIRE(hmm.isTrained());

    SECTION("transition matrix has correct dimensions") {
        arma::mat trans = hmm.getTransitionMatrix();
        CHECK(trans.n_rows == 2);
        CHECK(trans.n_cols == 2);
    }

    SECTION("transition matrix columns sum to 1") {
        arma::mat trans = hmm.getTransitionMatrix();
        arma::rowvec col_sums = arma::sum(trans, 0);
        CHECK_THAT(col_sums(0), Catch::Matchers::WithinAbs(1.0, 0.01));
        CHECK_THAT(col_sums(1), Catch::Matchers::WithinAbs(1.0, 0.01));
    }

    SECTION("diagonal dominance (states tend to persist)") {
        arma::mat trans = hmm.getTransitionMatrix();
        // With block_size=50, self-transition should be high
        CHECK(trans(0, 0) > 0.8);
        CHECK(trans(1, 1) > 0.8);
    }

    SECTION("untrained model returns empty matrix") {
        HiddenMarkovModelOperation untrained;
        arma::mat trans = untrained.getTransitionMatrix();
        CHECK(trans.empty());
    }
}

// ============================================================================
// Log-likelihood
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - logLikelihood", "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);
    hmm.train(data.features, data.labels, nullptr);
    REQUIRE(hmm.isTrained());

    SECTION("returns finite value on training data") {
        double ll = hmm.logLikelihood(data.features);
        CHECK(std::isfinite(ll));
    }

    SECTION("untrained model returns -infinity") {
        HiddenMarkovModelOperation untrained;
        double ll = untrained.logLikelihood(data.features);
        CHECK(ll == -std::numeric_limits<double>::infinity());
    }

    SECTION("empty features returns -infinity") {
        arma::mat empty_features;
        double ll = hmm.logLikelihood(empty_features);
        CHECK(ll == -std::numeric_limits<double>::infinity());
    }

    SECTION("dimension mismatch returns -infinity") {
        arma::mat wrong_dim(3, 10, arma::fill::randn);
        double ll = hmm.logLikelihood(wrong_dim);
        CHECK(ll == -std::numeric_limits<double>::infinity());
    }
}

// ============================================================================
// Multi-dimensional emissions
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - multi-dimensional emissions",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeMultiDimBlockSequence(40, 3, 42);

    SECTION("trains on 2D emission data") {
        bool ok = hmm.train(data.features, data.labels, nullptr);
        CHECK(ok);
        CHECK(hmm.numFeatures() == 2);
        CHECK(hmm.numClasses() == 2);
    }

    SECTION("predicts with high accuracy on 2D data") {
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::Row<std::size_t> predictions;
        hmm.predict(data.features, predictions);

        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("probability output has correct shape") {
        hmm.train(data.features, data.labels, nullptr);
        arma::mat probs;
        hmm.predictProbabilities(data.features, probs);
        CHECK(probs.n_rows == 2);
        CHECK(probs.n_cols == data.features.n_cols);
    }
}

// ============================================================================
// Save/load round-trip
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - save/load round-trip", "[MLCore][HMM]") {
    auto data = makeBlockSequence(50, 4, 42);

    SECTION("round-trip preserves predictions") {
        HiddenMarkovModelOperation original;
        original.train(data.features, data.labels, nullptr);
        REQUIRE(original.isTrained());

        arma::Row<std::size_t> original_preds;
        original.predict(data.features, original_preds);

        // Save
        std::stringstream ss;
        REQUIRE(original.save(ss));

        // Load into new instance
        HiddenMarkovModelOperation loaded;
        REQUIRE(loaded.load(ss));
        CHECK(loaded.isTrained());
        CHECK(loaded.numClasses() == original.numClasses());
        CHECK(loaded.numFeatures() == original.numFeatures());

        // Predictions should match
        arma::Row<std::size_t> loaded_preds;
        loaded.predict(data.features, loaded_preds);
        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(original_preds),
                arma::conv_to<arma::mat>::from(loaded_preds),
                "absdiff", 0.0));
    }

    SECTION("save fails on untrained model") {
        HiddenMarkovModelOperation untrained;
        std::stringstream ss;
        CHECK_FALSE(untrained.save(ss));
    }
}

// ============================================================================
// Registry integration
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - registry integration", "[MLCore][HMM]") {
    MLModelRegistry registry;

    SECTION("HMM is registered") {
        CHECK(registry.hasModel("Hidden Markov Model (Gaussian)"));
    }

    SECTION("HMM appears in BinaryClassification models") {
        auto names = registry.getModelNames(MLTaskType::BinaryClassification);
        bool found = false;
        for (auto const & name: names) {
            if (name == "Hidden Markov Model (Gaussian)") {
                found = true;
                break;
            }
        }
        CHECK(found);
    }

    SECTION("create returns a fresh HMM instance") {
        auto model = registry.create("Hidden Markov Model (Gaussian)");
        REQUIRE(model != nullptr);
        CHECK(model->getName() == "Hidden Markov Model (Gaussian)");
        CHECK_FALSE(model->isTrained());
        CHECK(model->isSequenceModel());
    }
}

// ============================================================================
// Base class sequence API default behavior
// ============================================================================

TEST_CASE("MLModelOperation - default trainSequences concatenates", "[MLCore][HMM]") {
    // Verify that the default trainSequences in the base class works
    // by using a non-HMM model (Random Forest)
    auto registry = MLModelRegistry{};
    auto rf = registry.create("Random Forest");
    REQUIRE(rf != nullptr);
    CHECK_FALSE(rf->isSequenceModel());

    arma::arma_rng::set_seed(42);
    arma::mat feat1 = arma::randn(2, 20);
    feat1.row(0) -= 2.0;
    feat1.row(1) -= 2.0;

    arma::mat feat2 = arma::randn(2, 20);
    feat2.row(0) += 2.0;
    feat2.row(1) += 2.0;

    arma::Row<std::size_t> lab1(20, arma::fill::zeros);
    arma::Row<std::size_t> lab2(20);
    lab2.fill(1);

    std::vector<arma::mat> seqs{feat1, feat2};
    std::vector<arma::Row<std::size_t>> labels{lab1, lab2};

    SECTION("trainSequences delegates to train for non-sequence models") {
        bool ok = rf->trainSequences(seqs, labels, nullptr);
        CHECK(ok);
        CHECK(rf->isTrained());
    }

    SECTION("predictSequences delegates to predict for non-sequence models") {
        rf->trainSequences(seqs, labels, nullptr);
        REQUIRE(rf->isTrained());

        std::vector<arma::Row<std::size_t>> predSeqs;
        bool ok = rf->predictSequences(seqs, predSeqs);
        CHECK(ok);
        REQUIRE(predSeqs.size() == 2);
        CHECK(predSeqs[0].n_elem == 20);
        CHECK(predSeqs[1].n_elem == 20);
    }
}

// ============================================================================
// Constrained Viterbi decoding
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - predictSequencesConstrained",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    // Train on the full sequence
    std::vector<arma::mat> trainSeqs{data.features};
    std::vector<arma::Row<std::size_t>> trainLabels{data.labels};
    REQUIRE(hmm.trainSequences(trainSeqs, trainLabels, nullptr));

    SECTION("constrained prediction matches unconstrained when no constraints") {
        // All nullopt — should produce identical results to predictSequences
        std::vector<std::optional<std::size_t>> constraints{std::nullopt};

        std::vector<arma::Row<std::size_t>> constrained_preds;
        bool ok = hmm.predictSequencesConstrained(
                trainSeqs, constrained_preds, constraints);
        REQUIRE(ok);
        REQUIRE(constrained_preds.size() == 1);

        std::vector<arma::Row<std::size_t>> unconstrained_preds;
        REQUIRE(hmm.predictSequences(trainSeqs, unconstrained_preds));

        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(constrained_preds[0]),
                arma::conv_to<arma::mat>::from(unconstrained_preds[0]),
                "absdiff", 0.0));
    }

    SECTION("constraining to correct initial state preserves accuracy") {
        // The first block is state 0, so constraining to 0 is correct
        std::vector<std::optional<std::size_t>> constraints{std::size_t{0}};

        std::vector<arma::Row<std::size_t>> preds;
        bool ok = hmm.predictSequencesConstrained(trainSeqs, preds, constraints);
        REQUIRE(ok);
        REQUIRE(preds.size() == 1);
        REQUIRE(preds[0].n_elem == data.labels.n_elem);

        // Should recover states with high accuracy
        std::size_t correct = arma::accu(preds[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("per-sequence constraints applied independently") {
        // Split into two halves
        std::size_t const half = data.features.n_cols / 2;
        arma::mat seq1 = data.features.cols(0, half - 1);
        arma::mat seq2 = data.features.cols(half, data.features.n_cols - 1);

        std::vector<arma::mat> seqs{seq1, seq2};
        // First half starts with state 0, second half starts with state 0
        // (block_size=50, 4 blocks: 0,1,0,1,0,1,0,1 — half=200, position 200 is state 0)
        std::vector<std::optional<std::size_t>> constraints{
                std::size_t{0}, std::size_t{0}};

        std::vector<arma::Row<std::size_t>> preds;
        bool ok = hmm.predictSequencesConstrained(seqs, preds, constraints);
        REQUIRE(ok);
        REQUIRE(preds.size() == 2);
        CHECK(preds[0].n_elem == half);
        CHECK(preds[1].n_elem == data.features.n_cols - half);
    }

    SECTION("mixed constraints — some constrained, some not") {
        std::size_t const half = data.features.n_cols / 2;
        arma::mat seq1 = data.features.cols(0, half - 1);
        arma::mat seq2 = data.features.cols(half, data.features.n_cols - 1);

        std::vector<arma::mat> seqs{seq1, seq2};
        // First sequence constrained, second unconstrained
        std::vector<std::optional<std::size_t>> constraints{
                std::size_t{0}, std::nullopt};

        std::vector<arma::Row<std::size_t>> preds;
        bool ok = hmm.predictSequencesConstrained(seqs, preds, constraints);
        REQUIRE(ok);
        REQUIRE(preds.size() == 2);
    }

    SECTION("initial distribution is restored after constrained prediction") {
        // Get unconstrained predictions before
        std::vector<arma::Row<std::size_t>> before_preds;
        REQUIRE(hmm.predictSequences(trainSeqs, before_preds));

        // Run constrained prediction (modifies Initial internally)
        std::vector<std::optional<std::size_t>> constraints{std::size_t{1}};
        std::vector<arma::Row<std::size_t>> constrained_preds;
        REQUIRE(hmm.predictSequencesConstrained(
                trainSeqs, constrained_preds, constraints));

        // Get unconstrained predictions after — should match before
        std::vector<arma::Row<std::size_t>> after_preds;
        REQUIRE(hmm.predictSequences(trainSeqs, after_preds));

        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(after_preds[0]),
                arma::conv_to<arma::mat>::from(before_preds[0]),
                "absdiff", 0.0));
    }
}

TEST_CASE("HiddenMarkovModelOperation - predictSequencesConstrained error handling",
          "[MLCore][HMM]") {

    SECTION("fails on untrained model") {
        HiddenMarkovModelOperation hmm;
        arma::mat features(1, 10, arma::fill::randn);
        std::vector<arma::mat> seqs{features};
        std::vector<arma::Row<std::size_t>> preds;
        std::vector<std::optional<std::size_t>> constraints{std::nullopt};
        CHECK_FALSE(hmm.predictSequencesConstrained(seqs, preds, constraints));
    }

    SECTION("fails with mismatched constraint vector size") {
        HiddenMarkovModelOperation hmm;
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        std::vector<arma::mat> seqs{data.features};
        std::vector<arma::Row<std::size_t>> preds;
        // Two constraints for one sequence — should fail
        std::vector<std::optional<std::size_t>> constraints{
                std::size_t{0}, std::size_t{1}};
        CHECK_FALSE(hmm.predictSequencesConstrained(seqs, preds, constraints));
    }

    SECTION("fails with out-of-range constraint state") {
        HiddenMarkovModelOperation hmm;
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        std::vector<arma::mat> seqs{data.features};
        std::vector<arma::Row<std::size_t>> preds;
        // State 99 is well beyond the 2-state model
        std::vector<std::optional<std::size_t>> constraints{std::size_t{99}};
        CHECK_FALSE(hmm.predictSequencesConstrained(seqs, preds, constraints));
    }

    SECTION("fails with empty sequences") {
        HiddenMarkovModelOperation hmm;
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        std::vector<arma::mat> seqs;
        std::vector<arma::Row<std::size_t>> preds;
        std::vector<std::optional<std::size_t>> constraints;
        CHECK_FALSE(hmm.predictSequencesConstrained(seqs, preds, constraints));
    }

    SECTION("fails with feature dimension mismatch") {
        HiddenMarkovModelOperation hmm;
        auto data = makeBlockSequence(20, 2, 42);
        hmm.train(data.features, data.labels, nullptr);
        REQUIRE(hmm.isTrained());

        arma::mat wrong_dim(3, 10, arma::fill::randn);
        std::vector<arma::mat> seqs{wrong_dim};
        std::vector<arma::Row<std::size_t>> preds;
        std::vector<std::optional<std::size_t>> constraints{std::nullopt};
        CHECK_FALSE(hmm.predictSequencesConstrained(seqs, preds, constraints));
    }
}

TEST_CASE("MLModelOperation - predictSequencesConstrained default delegates",
          "[MLCore][HMM]") {
    // Non-sequence models should ignore constraints and delegate to predictSequences
    auto registry = MLModelRegistry{};
    auto rf = registry.create("Random Forest");
    REQUIRE(rf != nullptr);

    arma::mat feat1(2, 20, arma::fill::randn);
    arma::Row<std::size_t> lab1(20, arma::fill::zeros);

    std::vector<arma::mat> seqs{feat1};
    std::vector<arma::Row<std::size_t>> labels{lab1};
    rf->trainSequences(seqs, labels, nullptr);
    REQUIRE(rf->isTrained());

    std::vector<arma::Row<std::size_t>> preds;
    std::vector<std::optional<std::size_t>> constraints{std::size_t{0}};
    bool ok = rf->predictSequencesConstrained(seqs, preds, constraints);
    CHECK(ok);
    REQUIRE(preds.size() == 1);
    CHECK(preds[0].n_elem == 20);
}

// ============================================================================
// Diagonal covariance HMM
// ============================================================================

TEST_CASE("HiddenMarkovModelOperation - diagonal covariance training",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    HMMParameters params;
    params.num_states = 2;
    params.use_diagonal_covariance = true;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

    SECTION("trains successfully with diagonal covariance") {
        bool ok = hmm.trainSequences(seqs, labelSeqs, &params);
        CHECK(ok);
        CHECK(hmm.isTrained());
        CHECK(hmm.numClasses() == 2);
        CHECK(hmm.numFeatures() == 1);
        CHECK(hmm.isDiagonalCovariance());
    }

    SECTION("full covariance model reports isDiagonalCovariance == false") {
        params.use_diagonal_covariance = false;
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());
        CHECK_FALSE(hmm.isDiagonalCovariance());
    }

    SECTION("Viterbi decoding recovers states with high accuracy") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        std::vector<arma::Row<std::size_t>> predSeqs;
        bool ok = hmm.predictSequences(seqs, predSeqs);
        REQUIRE(ok);
        REQUIRE(predSeqs.size() == 1);

        std::size_t correct = arma::accu(predSeqs[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("Forward-Backward probabilities have correct shape") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        arma::mat probs;
        bool ok = hmm.predictProbabilities(data.features, probs);
        REQUIRE(ok);
        CHECK(probs.n_rows == 2);
        CHECK(probs.n_cols == data.features.n_cols);
    }

    SECTION("transition matrix is valid") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        arma::mat trans = hmm.getTransitionMatrix();
        CHECK(trans.n_rows == 2);
        CHECK(trans.n_cols == 2);
        arma::rowvec col_sums = arma::sum(trans, 0);
        CHECK_THAT(col_sums(0), Catch::Matchers::WithinAbs(1.0, 0.01));
        CHECK_THAT(col_sums(1), Catch::Matchers::WithinAbs(1.0, 0.01));
    }

    SECTION("log-likelihood is finite") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        double ll = hmm.logLikelihood(data.features);
        CHECK(std::isfinite(ll));
    }
}

TEST_CASE("HiddenMarkovModelOperation - diagonal covariance multi-dimensional",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeMultiDimBlockSequence(40, 3, 42);

    HMMParameters params;
    params.num_states = 2;
    params.use_diagonal_covariance = true;

    SECTION("trains and predicts on 2D data") {
        bool ok = hmm.train(data.features, data.labels, &params);
        REQUIRE(ok);
        CHECK(hmm.numFeatures() == 2);
        CHECK(hmm.isDiagonalCovariance());

        arma::Row<std::size_t> predictions;
        hmm.predict(data.features, predictions);

        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }
}

TEST_CASE("HiddenMarkovModelOperation - diagonal covariance save/load",
          "[MLCore][HMM]") {
    auto data = makeBlockSequence(50, 4, 42);

    HMMParameters params;
    params.use_diagonal_covariance = true;

    SECTION("round-trip preserves diagonal model") {
        HiddenMarkovModelOperation original;
        original.train(data.features, data.labels, &params);
        REQUIRE(original.isTrained());
        REQUIRE(original.isDiagonalCovariance());

        arma::Row<std::size_t> original_preds;
        original.predict(data.features, original_preds);

        // Save
        std::stringstream ss;
        REQUIRE(original.save(ss));

        // Load into new instance
        HiddenMarkovModelOperation loaded;
        REQUIRE(loaded.load(ss));
        CHECK(loaded.isTrained());
        CHECK(loaded.isDiagonalCovariance());
        CHECK(loaded.numClasses() == original.numClasses());
        CHECK(loaded.numFeatures() == original.numFeatures());

        // Predictions should match
        arma::Row<std::size_t> loaded_preds;
        loaded.predict(data.features, loaded_preds);
        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(original_preds),
                arma::conv_to<arma::mat>::from(loaded_preds),
                "absdiff", 0.0));
    }
}

TEST_CASE("HiddenMarkovModelOperation - diagonal constrained Viterbi",
          "[MLCore][HMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    HMMParameters params;
    params.use_diagonal_covariance = true;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};
    REQUIRE(hmm.trainSequences(seqs, labelSeqs, &params));

    SECTION("constrained prediction works with diagonal model") {
        std::vector<std::optional<std::size_t>> constraints{std::size_t{0}};
        std::vector<arma::Row<std::size_t>> preds;
        bool ok = hmm.predictSequencesConstrained(seqs, preds, constraints);
        REQUIRE(ok);
        REQUIRE(preds.size() == 1);

        std::size_t correct = arma::accu(preds[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }
}

// ============================================================================
// High-dimensional tests: diagonal vs full covariance
// ============================================================================

namespace {

/**
 * @brief Generate high-dimensional 2-state data with some near-zero-variance
 *        features, mimicking real neural data.
 *
 * @param num_features  Total feature dimensionality
 * @param informative   Number of informative features with clear class separation
 * @param block_size    Frames per state block
 * @param num_blocks    Number of state-0/state-1 pairs
 * @param seed          Random seed
 */
SyntheticSequenceData makeHighDimSequence(
        std::size_t num_features = 64,
        std::size_t informative = 16,
        std::size_t block_size = 200,
        std::size_t num_blocks = 4,
        arma::arma_rng::seed_type seed = 123) {
    arma::arma_rng::set_seed(seed);

    std::size_t const total = block_size * num_blocks * 2;
    SyntheticSequenceData data;
    data.features.set_size(num_features, total);
    data.labels.set_size(total);

    std::size_t col = 0;
    for (std::size_t b = 0; b < num_blocks; ++b) {
        for (int state = 0; state < 2; ++state) {
            double const sign = (state == 0) ? -1.0 : 1.0;
            for (std::size_t i = 0; i < block_size; ++i) {
                // Informative features: well-separated means
                for (std::size_t f = 0; f < informative; ++f) {
                    data.features(f, col) = sign * 2.0 + arma::randn() * 0.5;
                }
                // Near-zero-variance features (constant + tiny noise)
                for (std::size_t f = informative; f < num_features; ++f) {
                    data.features(f, col) = 5.0 + arma::randn() * 1e-8;
                }
                data.labels(col) = static_cast<std::size_t>(state);
                ++col;
            }
        }
    }

    return data;
}

}// anonymous namespace

TEST_CASE("HiddenMarkovModelOperation - diagonal vs full high-dimensional",
          "[MLCore][HMM]") {
    // Scenario: 64 features, 16 informative, rest near-zero-variance.
    // Both models should achieve high accuracy after the regularization fix.
    auto data = makeHighDimSequence(64, 16, 200, 4, 42);

    // Split into train (first 3 blocks) and test (last block)
    std::size_t const block_size = 200;
    std::size_t const train_cols = block_size * 6;// 3 pairs × 2 states
    std::size_t const test_start = train_cols;
    std::size_t const test_cols = data.features.n_cols - train_cols;

    arma::mat train_features = data.features.cols(0, train_cols - 1);
    arma::Row<std::size_t> train_labels = data.labels.subvec(0, train_cols - 1);
    arma::mat test_features = data.features.cols(test_start, data.features.n_cols - 1);
    arma::Row<std::size_t> test_labels = data.labels.subvec(test_start, data.labels.n_elem - 1);

    REQUIRE(test_cols > 0);

    std::vector<arma::mat> train_seqs{train_features};
    std::vector<arma::Row<std::size_t>> train_label_seqs{train_labels};
    std::vector<arma::mat> test_seqs{test_features};

    SECTION("full covariance achieves high accuracy on held-out data") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_diagonal_covariance = false;

        REQUIRE(hmm.trainSequences(train_seqs, train_label_seqs, &params));

        std::vector<arma::Row<std::size_t>> preds;
        REQUIRE(hmm.predictSequences(test_seqs, preds));
        REQUIRE(preds.size() == 1);

        std::size_t correct = arma::accu(preds[0] == test_labels);
        double accuracy = static_cast<double>(correct) / test_labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("diagonal covariance achieves high accuracy on held-out data") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_diagonal_covariance = true;

        REQUIRE(hmm.trainSequences(train_seqs, train_label_seqs, &params));

        std::vector<arma::Row<std::size_t>> preds;
        REQUIRE(hmm.predictSequences(test_seqs, preds));
        REQUIRE(preds.size() == 1);

        std::size_t correct = arma::accu(preds[0] == test_labels);
        double accuracy = static_cast<double>(correct) / test_labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("both variants produce comparable accuracy") {
        HiddenMarkovModelOperation hmm_full;
        HiddenMarkovModelOperation hmm_diag;

        HMMParameters params_full;
        params_full.num_states = 2;
        params_full.use_diagonal_covariance = false;

        HMMParameters params_diag;
        params_diag.num_states = 2;
        params_diag.use_diagonal_covariance = true;

        REQUIRE(hmm_full.trainSequences(train_seqs, train_label_seqs, &params_full));
        REQUIRE(hmm_diag.trainSequences(train_seqs, train_label_seqs, &params_diag));

        std::vector<arma::Row<std::size_t>> preds_full;
        std::vector<arma::Row<std::size_t>> preds_diag;
        REQUIRE(hmm_full.predictSequences(test_seqs, preds_full));
        REQUIRE(hmm_diag.predictSequences(test_seqs, preds_diag));

        auto accuracy = [&](arma::Row<std::size_t> const & p) {
            return static_cast<double>(arma::accu(p == test_labels)) / test_labels.n_elem;
        };

        double acc_full = accuracy(preds_full[0]);
        double acc_diag = accuracy(preds_diag[0]);

        // Both should be good; diagonal should not be dramatically worse
        CHECK(acc_full > 0.90);
        CHECK(acc_diag > 0.90);
        // Accuracy gap should be small (< 15 percentage points)
        CHECK(std::abs(acc_full - acc_diag) < 0.15);
    }
}

TEST_CASE("HiddenMarkovModelOperation - diagonal regularizes near-zero variances",
          "[MLCore][HMM]") {
    // 32 features: 8 informative, 24 with essentially zero variance.
    // Without regularization the diagonal model would fail on this data.
    auto data = makeHighDimSequence(32, 8, 150, 3, 99);

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> label_seqs{data.labels};

    SECTION("diagonal model trains and predicts successfully") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_diagonal_covariance = true;

        bool ok = hmm.trainSequences(seqs, label_seqs, &params);
        REQUIRE(ok);

        arma::Row<std::size_t> predictions;
        ok = hmm.predict(data.features, predictions);
        REQUIRE(ok);

        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("log-likelihood is finite for diagonal model") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_diagonal_covariance = true;

        REQUIRE(hmm.trainSequences(seqs, label_seqs, &params));

        double ll = hmm.logLikelihood(data.features);
        CHECK(std::isfinite(ll));
    }

    SECTION("forward-backward probabilities are valid") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_diagonal_covariance = true;

        REQUIRE(hmm.trainSequences(seqs, label_seqs, &params));

        arma::mat probs;
        bool ok = hmm.predictProbabilities(data.features, probs);
        REQUIRE(ok);
        REQUIRE(probs.n_rows == 2);
        REQUIRE(probs.n_cols == data.features.n_cols);

        // All probabilities should be finite and non-negative
        CHECK(probs.is_finite());
        CHECK(arma::all(arma::vectorise(probs) >= 0.0));

        // Columns should sum to approximately 1.0
        arma::rowvec col_sums = arma::sum(probs, 0);
        for (std::size_t c = 0; c < col_sums.n_elem; ++c) {
            CHECK_THAT(col_sums(c), Catch::Matchers::WithinAbs(1.0, 0.01));
        }
    }
}

TEST_CASE("HiddenMarkovModelOperation - high-dim save/load diagonal",
          "[MLCore][HMM]") {
    // Verify that the regularized diagonal model round-trips correctly
    auto data = makeHighDimSequence(32, 8, 100, 2, 77);

    HiddenMarkovModelOperation original;
    HMMParameters params;
    params.num_states = 2;
    params.use_diagonal_covariance = true;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> label_seqs{data.labels};
    REQUIRE(original.trainSequences(seqs, label_seqs, &params));

    arma::Row<std::size_t> original_preds;
    REQUIRE(original.predict(data.features, original_preds));

    SECTION("predictions match after save/load") {
        std::stringstream ss;
        REQUIRE(original.save(ss));

        HiddenMarkovModelOperation loaded;
        REQUIRE(loaded.load(ss));

        CHECK(loaded.isDiagonalCovariance());
        CHECK(loaded.numFeatures() == 32);

        arma::Row<std::size_t> loaded_preds;
        REQUIRE(loaded.predict(data.features, loaded_preds));

        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(original_preds),
                arma::conv_to<arma::mat>::from(loaded_preds),
                "absdiff", 0.0));
    }
}

// ============================================================================
// GMM emission HMM tests
// ============================================================================

namespace {

/**
 * @brief Generate 2-state data where each state has a multi-modal distribution
 *
 * State 0: bimodal emission around -3.0 and -1.0
 * State 1: bimodal emission around +1.0 and +3.0
 *
 * This data is specifically designed to benefit from GMM emissions
 * because a single Gaussian per state cannot capture the bimodality.
 */
SyntheticSequenceData makeMultiModalBlockSequence(
        std::size_t block_size = 60,
        std::size_t num_blocks = 4,
        arma::arma_rng::seed_type seed = 42) {
    arma::arma_rng::set_seed(seed);

    std::size_t const total = block_size * num_blocks * 2;
    SyntheticSequenceData data;
    data.features.set_size(1, total);
    data.labels.set_size(total);

    std::size_t col = 0;
    for (std::size_t b = 0; b < num_blocks; ++b) {
        // State 0 block — bimodal around -3 and -1
        for (std::size_t i = 0; i < block_size; ++i) {
            double const center = (i % 2 == 0) ? -3.0 : -1.0;
            data.features(0, col) = center + arma::randn() * 0.2;
            data.labels(col) = 0;
            ++col;
        }
        // State 1 block — bimodal around +1 and +3
        for (std::size_t i = 0; i < block_size; ++i) {
            double const center = (i % 2 == 0) ? +1.0 : +3.0;
            data.features(0, col) = center + arma::randn() * 0.2;
            data.labels(col) = 1;
            ++col;
        }
    }

    return data;
}

}// anonymous namespace

TEST_CASE("HiddenMarkovModelOperation - GMM emissions training", "[MLCore][HMM][GMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    HMMParameters params;
    params.num_states = 2;
    params.use_gmm_emissions = true;
    params.num_gaussians = 2;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

    SECTION("trains successfully with GMM emissions") {
        bool ok = hmm.trainSequences(seqs, labelSeqs, &params);
        CHECK(ok);
        CHECK(hmm.isTrained());
        CHECK(hmm.numClasses() == 2);
        CHECK(hmm.numFeatures() == 1);
        CHECK(hmm.isGMMEmissions());
        CHECK(hmm.numGaussiansPerState() == 2);
    }

    SECTION("non-GMM model reports isGMMEmissions == false") {
        params.use_gmm_emissions = false;
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());
        CHECK_FALSE(hmm.isGMMEmissions());
        CHECK(hmm.numGaussiansPerState() == 0);
    }

    SECTION("Viterbi decoding recovers states with high accuracy") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        std::vector<arma::Row<std::size_t>> predSeqs;
        bool ok = hmm.predictSequences(seqs, predSeqs);
        REQUIRE(ok);
        REQUIRE(predSeqs.size() == 1);

        std::size_t correct = arma::accu(predSeqs[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("Forward-Backward probabilities have correct shape") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        arma::mat probs;
        bool ok = hmm.predictProbabilities(data.features, probs);
        REQUIRE(ok);
        CHECK(probs.n_rows == 2);
        CHECK(probs.n_cols == data.features.n_cols);

        // Columns should sum to approximately 1.0
        arma::rowvec col_sums = arma::sum(probs, 0);
        for (std::size_t c = 0; c < col_sums.n_elem; ++c) {
            CHECK_THAT(col_sums(c), Catch::Matchers::WithinAbs(1.0, 0.01));
        }
    }

    SECTION("transition matrix is valid") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        arma::mat trans = hmm.getTransitionMatrix();
        CHECK(trans.n_rows == 2);
        CHECK(trans.n_cols == 2);
        arma::rowvec col_sums = arma::sum(trans, 0);
        CHECK_THAT(col_sums(0), Catch::Matchers::WithinAbs(1.0, 0.01));
        CHECK_THAT(col_sums(1), Catch::Matchers::WithinAbs(1.0, 0.01));
    }

    SECTION("log-likelihood is finite") {
        hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(hmm.isTrained());

        double ll = hmm.logLikelihood(data.features);
        CHECK(std::isfinite(ll));
    }
}

TEST_CASE("HiddenMarkovModelOperation - GMM emissions multi-modal data",
          "[MLCore][HMM][GMM]") {
    auto data = makeMultiModalBlockSequence(60, 4, 42);

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

    SECTION("GMM model trains on multi-modal data") {
        HiddenMarkovModelOperation hmm;
        HMMParameters params;
        params.num_states = 2;
        params.use_gmm_emissions = true;
        params.num_gaussians = 2;

        bool ok = hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(ok);

        arma::Row<std::size_t> predictions;
        ok = hmm.predict(data.features, predictions);
        REQUIRE(ok);

        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.85);
    }
}

TEST_CASE("HiddenMarkovModelOperation - diagonal GMM emissions",
          "[MLCore][HMM][GMM]") {
    auto data = makeMultiDimBlockSequence(40, 3, 42);

    HMMParameters params;
    params.num_states = 2;
    params.use_gmm_emissions = true;
    params.use_diagonal_covariance = true;
    params.num_gaussians = 2;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};

    SECTION("trains and predicts with diagonal GMM emissions") {
        HiddenMarkovModelOperation hmm;
        bool ok = hmm.trainSequences(seqs, labelSeqs, &params);
        REQUIRE(ok);
        CHECK(hmm.isGMMEmissions());
        CHECK(hmm.isDiagonalCovariance());
        CHECK(hmm.numGaussiansPerState() == 2);
        CHECK(hmm.numFeatures() == 2);

        arma::Row<std::size_t> predictions;
        ok = hmm.predict(data.features, predictions);
        REQUIRE(ok);

        std::size_t correct = arma::accu(predictions == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.85);
    }
}

TEST_CASE("HiddenMarkovModelOperation - GMM emissions save/load",
          "[MLCore][HMM][GMM]") {
    auto data = makeBlockSequence(50, 4, 42);

    SECTION("round-trip preserves GMM model") {
        HiddenMarkovModelOperation original;
        HMMParameters params;
        params.num_states = 2;
        params.use_gmm_emissions = true;
        params.num_gaussians = 2;

        original.train(data.features, data.labels, &params);
        REQUIRE(original.isTrained());
        REQUIRE(original.isGMMEmissions());

        arma::Row<std::size_t> original_preds;
        original.predict(data.features, original_preds);

        std::stringstream ss;
        REQUIRE(original.save(ss));

        HiddenMarkovModelOperation loaded;
        REQUIRE(loaded.load(ss));
        CHECK(loaded.isTrained());
        CHECK(loaded.isGMMEmissions());
        CHECK(loaded.numGaussiansPerState() == 2);
        CHECK(loaded.numClasses() == original.numClasses());
        CHECK(loaded.numFeatures() == original.numFeatures());

        arma::Row<std::size_t> loaded_preds;
        loaded.predict(data.features, loaded_preds);
        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(original_preds),
                arma::conv_to<arma::mat>::from(loaded_preds),
                "absdiff", 0.0));
    }

    SECTION("round-trip preserves diagonal GMM model") {
        HiddenMarkovModelOperation original;
        HMMParameters params;
        params.num_states = 2;
        params.use_gmm_emissions = true;
        params.use_diagonal_covariance = true;
        params.num_gaussians = 3;

        original.train(data.features, data.labels, &params);
        REQUIRE(original.isTrained());
        REQUIRE(original.isGMMEmissions());
        REQUIRE(original.isDiagonalCovariance());

        arma::Row<std::size_t> original_preds;
        original.predict(data.features, original_preds);

        std::stringstream ss;
        REQUIRE(original.save(ss));

        HiddenMarkovModelOperation loaded;
        REQUIRE(loaded.load(ss));
        CHECK(loaded.isTrained());
        CHECK(loaded.isGMMEmissions());
        CHECK(loaded.isDiagonalCovariance());
        CHECK(loaded.numGaussiansPerState() == 3);

        arma::Row<std::size_t> loaded_preds;
        loaded.predict(data.features, loaded_preds);
        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(original_preds),
                arma::conv_to<arma::mat>::from(loaded_preds),
                "absdiff", 0.0));
    }
}

TEST_CASE("HiddenMarkovModelOperation - GMM constrained Viterbi",
          "[MLCore][HMM][GMM]") {
    HiddenMarkovModelOperation hmm;
    auto data = makeBlockSequence(50, 4, 42);

    HMMParameters params;
    params.num_states = 2;
    params.use_gmm_emissions = true;
    params.num_gaussians = 2;

    std::vector<arma::mat> seqs{data.features};
    std::vector<arma::Row<std::size_t>> labelSeqs{data.labels};
    REQUIRE(hmm.trainSequences(seqs, labelSeqs, &params));

    SECTION("constrained prediction works with GMM model") {
        std::vector<std::optional<std::size_t>> constraints{std::size_t{0}};
        std::vector<arma::Row<std::size_t>> preds;
        bool ok = hmm.predictSequencesConstrained(seqs, preds, constraints);
        REQUIRE(ok);
        REQUIRE(preds.size() == 1);

        std::size_t correct = arma::accu(preds[0] == data.labels);
        double accuracy = static_cast<double>(correct) / data.labels.n_elem;
        CHECK(accuracy > 0.90);
    }

    SECTION("initial distribution is restored after constrained prediction") {
        std::vector<arma::Row<std::size_t>> before_preds;
        REQUIRE(hmm.predictSequences(seqs, before_preds));

        std::vector<std::optional<std::size_t>> constraints{std::size_t{1}};
        std::vector<arma::Row<std::size_t>> constrained_preds;
        REQUIRE(hmm.predictSequencesConstrained(seqs, constrained_preds, constraints));

        std::vector<arma::Row<std::size_t>> after_preds;
        REQUIRE(hmm.predictSequences(seqs, after_preds));

        CHECK(arma::approx_equal(
                arma::conv_to<arma::mat>::from(after_preds[0]),
                arma::conv_to<arma::mat>::from(before_preds[0]),
                "absdiff", 0.0));
    }
}
