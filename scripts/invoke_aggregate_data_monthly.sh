#!/usr/bin/env bash
set -euo pipefail

FUNCTION_NAME="KuukiAggregateData"
REGION="eu-west-1"

mkdir -p responses

for year in {2022..2027}; do
  for month in {1..12}; do
    if (( year == 2027 && month > 1 )); then
      break 2
    fi

    printf -v scheduled_time '%04d-%02d-01T12:00:00Z' "$year" "$month"
    printf -v payload '{"frequency":"monthly","scheduledTime":"%s"}' "$scheduled_time"
    printf -v month_str '%02d' "$month"

    mkdir -p /tmp/responses
    response_file="/tmp/responses/${FUNCTION_NAME}-${year}-${month_str}.json"

    echo "Invoking ${FUNCTION_NAME} with scheduledTime=${scheduled_time}"

    aws lambda invoke \
      --function-name "$FUNCTION_NAME" \
      --region "$REGION" \
      --invocation-type RequestResponse \
      --cli-binary-format raw-in-base64-out \
      --payload "$payload" \
      "$response_file"
  done
done

echo "All invocations completed."