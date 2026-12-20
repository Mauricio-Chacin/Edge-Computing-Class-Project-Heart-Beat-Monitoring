////////////////////////////////////////////////////////////////////////////////////
//                                                                                //
//      ei_anomaly.cpp: Edge Impulse Anomaly Model Wrapper                        //
//                                                                                //
//      Description: Small wrapper around the Edge Impulse library. It runs the   //
//                   K-means anomaly model on one window of BPM, SpO2 and         //
//                   temperature and returns the anomaly score, through plain C   //
//                   functions that main.c can call.                              //
//                                                                                //
//      Name: Gianluca                                                            //
//                                                                                //
//      Date: December 18, 2026                                                   //
//                                                                                //
////////////////////////////////////////////////////////////////////////////////////

#include "ei_anomaly.h"
#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

// The model must have 3 inputs (bpm, spo2, temp_c) and be a K-means anomaly model
static_assert(EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME == 3, "Expected 3 axes: bpm, spo2, temp_c");
static_assert(EI_CLASSIFIER_HAS_ANOMALY == EI_ANOMALY_TYPE_KMEANS, "Expected a K-means anomaly model");

////////////////////////////////////////////////////////////////////////////////////
// Function:    ei_anomaly_window_rows                                            //
// Description: Gives the number of rows (one per second) the model needs in a    //
//              window.                                                           //
// Parameters:  None.                                                             //
// Returns:     The number of rows (int), 10 for this model.                      //
////////////////////////////////////////////////////////////////////////////////////
extern "C" int ei_anomaly_window_rows(void)
{
    return EI_CLASSIFIER_RAW_SAMPLE_COUNT;
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    ei_anomaly_score                                                  //
// Description: Converts the window into an Edge Impulse signal, runs the K-means //
//              anomaly model and reads the anomaly score from the result.        //
// Parameters:  window - rows of bpm, spo2, temp_c, oldest row first. score -     //
//              pointer where the anomaly score is stored.                        //
// Returns:     true on success, false if the model failed. Score below 0 =       //
//              inside a normal cluster; higher = further from normal.            //
////////////////////////////////////////////////////////////////////////////////////
extern "C" bool ei_anomaly_score(const float *window, float *score)
{
    signal_t signal;
    if (ei::numpy::signal_from_buffer(window, EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE, &signal) != 0) {
        return false;
    }
    ei_impulse_result_t result = {};
    if (run_classifier(&signal, &result, false) != EI_IMPULSE_OK) {
        return false;
    }
    *score = result.anomaly;
    return true;
}
