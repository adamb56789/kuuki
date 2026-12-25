#!/usr/bin/env bash
set -euo pipefail

FUNCTION_NAME="KuukiAggregateData"
REGION="eu-west-1"

mkdir -p responses

for year in {2023..2027}; do
  printf -v scheduled_time '%04d-01-01T12:00:00Z' "$year"
  printf -v payload '{"frequency":"yearly","scheduledTime":"%s"}' "$scheduled_time"

  mkdir -p /tmp/responses
  response_file="/tmp/responses/${FUNCTION_NAME}-${year}.json"

  echo "Invoking ${FUNCTION_NAME} with scheduledTime=${scheduled_time}"

  aws lambda invoke \
    --function-name "$FUNCTION_NAME" \
    --region "$REGION" \
    --invocation-type RequestResponse \
    --cli-binary-format raw-in-base64-out \
    --payload "$payload" \
    "$response_file"
done

echo "All invocations completed."