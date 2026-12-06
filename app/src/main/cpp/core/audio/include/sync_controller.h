//
// Created by 张思腾 on 2026/12/6.
//
#pragma once
#include<optional>

enum class SyncAction {
    kDisplay,
    kWait,
    kDrop
};

struct SyncDecision {
    SyncAction action;
    double wait_seconds = 0.0;
};

class SyncController {
public:

    SyncDecision Decide(
            double video_pts,
            std::optional<double> audio_pts
    ) {
        if (!audio_pts.has_value()) {
            return {SyncAction::kDisplay, 0.0};
        }

        double diff = video_pts - *audio_pts;

        if (diff > sync_threshold_) {
            return {
                    SyncAction::kWait,
                    std::min(diff, 1.0)
            };
        }

        if (diff < -drop_threshold_) {
            return {SyncAction::kDrop, 0.0};
        }

        return {SyncAction::kDisplay, 0.0};
    }

private:
    double sync_threshold_ = 0.005;
    double drop_threshold_ = 0.100;
};