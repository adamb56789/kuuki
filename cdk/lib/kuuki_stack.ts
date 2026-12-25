import {Construct} from "constructs";
import {Duration, Stack, StackProps} from "aws-cdk-lib";
import {Code, Function as LambdaFunction, FunctionUrlAuthType, Runtime} from "aws-cdk-lib/aws-lambda";
import * as path from "node:path";
import {AttributeType, Billing, ITableV2, TableV2} from "aws-cdk-lib/aws-dynamodb";
import {StringParameter} from "aws-cdk-lib/aws-ssm";
import {Bucket} from "aws-cdk-lib/aws-s3";
import {Schedule, ScheduleExpression, ScheduleTargetInput} from "aws-cdk-lib/aws-scheduler";
import {LambdaInvoke} from "aws-cdk-lib/aws-scheduler-targets";
import {Queue} from "aws-cdk-lib/aws-sqs";
import {Topic} from "aws-cdk-lib/aws-sns";
import {ComparisonOperator} from "aws-cdk-lib/aws-cloudwatch";
import {SnsAction} from "aws-cdk-lib/aws-cloudwatch-actions";

export class KuukiStack extends Stack {
    private alarmTopic: Topic;

    constructor(scope: Construct, id: string, props?: StackProps) {
        super(scope, id, props);

        this.alarmTopic = new Topic(this, 'alarmTopic', {topicName: "EmailAdminAlarms"});

        const userDeviceTable = new TableV2(this, "UserDeviceTable", {
            tableName: "UserDevice",
            partitionKey: {name: "PK", type: AttributeType.STRING},
            sortKey: {name: "SK", type: AttributeType.STRING},
            globalSecondaryIndexes: [
                {
                    indexName: "by_user",
                    partitionKey: {name: "user_id", type: AttributeType.STRING},
                    sortKey: {name: "PK", type: AttributeType.STRING},
                }
            ],
            deletionProtection: true,
            pointInTimeRecoverySpecification: {
                pointInTimeRecoveryEnabled: true
            },
            billing: Billing.onDemand(),
        });

        const measurementsTableReference = TableV2.fromTableName(this, "MeasurementsTable", "MeasurementsTable");

        const aggregatedDataBucket = new Bucket(this, "aggregatedDataBucket", {
            bucketName: "kuuki-aggregated-data",
        });

        this.createAggregationResources(userDeviceTable, measurementsTableReference, aggregatedDataBucket);

        const apiKeyReference = StringParameter.fromStringParameterName(this, "apiKey", "/kuuki/api_key");

        const getLatestDataLambda = new LambdaFunction(this, "getLatestData", {
            functionName: "GetLatestData",
            runtime: Runtime.PROVIDED_AL2023,
            code: Code.fromAsset(path.join(__dirname, "..", "..", "cmake-build-release", "get_latest_data.zip")),
            handler: "handler", // unused by our runtime
            memorySize: 1769, // 1 CPU, can be decreased after testing
            reservedConcurrentExecutions: 1, // denial-of-wallet protection
            environment: {
                API_KEY: apiKeyReference.stringValue,
            },
        });

        measurementsTableReference.grantReadData(getLatestDataLambda);
        userDeviceTable.grantReadData(getLatestDataLambda);
        apiKeyReference.grantRead(getLatestDataLambda);

        getLatestDataLambda.addFunctionUrl({authType: FunctionUrlAuthType.NONE});
    }

    private createAggregationResources(userDeviceTable: ITableV2, measurementsTable: ITableV2, aggregationBucket: Bucket) {
        const aggregateDataDlq = new Queue(this, "aggregateDataDlq", {queueName: "KuukiAggregateDataDLQ"});

        const aggregateDataLambda = new LambdaFunction(this, "aggregateDataLambda", {
            functionName: "KuukiAggregateData",
            runtime: Runtime.PROVIDED_AL2023,
            code: Code.fromAsset(path.join(__dirname, "..", "..", "cmake-build-release", "aggregate_data.zip")),
            handler: "handler", // unused by our runtime
            timeout: Duration.minutes(15),
            memorySize: 128,
            deadLetterQueue: aggregateDataDlq,
            maxEventAge: Duration.hours(6),
        });

        userDeviceTable.grantReadData(aggregateDataLambda);
        measurementsTable.grantReadData(aggregateDataLambda);
        aggregationBucket.grantReadWrite(aggregateDataLambda);

        // Monthly schedule runs at 1 AM, giving time for data from the last of the past month to come in late.
        // Yearly schedule runs at 12 PM, giving time for the monthly run to complete and have potentially failed and been fixed.
        new Schedule(this, "monthlyAggregationSchedule", {
            scheduleName: "KuukiMonthlyAggregation",
            schedule: ScheduleExpression.cron({day: "1", hour: "1", minute: "0"}),
            target: new LambdaInvoke(aggregateDataLambda, {
                input: ScheduleTargetInput.fromObject({
                    frequency: "monthly",
                    scheduledTime: "<aws.scheduler.scheduled-time>"
                }),
                maxEventAge: Duration.hours(23),
                deadLetterQueue: aggregateDataDlq,
            }),
        });
        new Schedule(this, "yearlyAggregationSchedule", {
            scheduleName: "KuukiYearlyAggregation",
            schedule: ScheduleExpression.cron({month: "1", day: "1", hour: "12", minute: "0"}),
            target: new LambdaInvoke(aggregateDataLambda, {
                input: ScheduleTargetInput.fromObject({
                    frequency: "yearly",
                    scheduledTime: "<aws.scheduler.scheduled-time>"
                }),
                maxEventAge: Duration.hours(12),
                deadLetterQueue: aggregateDataDlq,
            }),
        });

        aggregateDataLambda.metricErrors().createAlarm(this, "aggregateDataLambdaErrors", {
            alarmName: "KuukiAggregateData-Lambda-Errors",
            comparisonOperator: ComparisonOperator.GREATER_THAN_THRESHOLD,
            evaluationPeriods: 1,
            threshold: 1,
        }).addAlarmAction(new SnsAction(this.alarmTopic));
    }
}
